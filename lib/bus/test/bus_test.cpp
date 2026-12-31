// SPDX-License-Identifier: Apache-2.0
//
// The bus on a PC, all nodes in one program. Time is made up in the first
// part, so that every run is the same; the second part is threads against
// each other.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

#include "odin/eigen.hpp"
#include "odin/node/commander.hpp"
#include "odin/node/control.hpp"
#include "odin/node/imu.hpp"
#include "odin/node/logger.hpp"

using namespace odin;
using bus::Status;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x);                                    \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

msg::Attitude attitude(std::uint64_t n) {
    msg::Attitude a;
    a.count = n;
    a.rate = {float(n % 1000), float(n % 1000) + 1, float(n % 1000) + 2};
    a.source = msg::Attitude::SOURCE_IMU;
    return a;
}

void states() {
    auto& in = node::control::attitude;
    auto& slow = node::logger::attitude;                // 50 Hz: one per 20 ms
    CHECK(!in.latest() && !in.update() && !slow.update(0));
    node::imu::attitude.publish(attitude(1), 1000);
    CHECK(node::control::signal.wait(0));               // it asked for that,
    CHECK(!node::logger::signal.wait(0));               // these did not
    CHECK(!node::commander::signal.wait(0));
    auto a = in.update();
    CHECK(a && a->data == attitude(1) && a->time_us == 1000 && a->missed == 0);
    CHECK(!in.update() && in.latest());                 // seen, but still there
    for (unsigned n = 2; n <= 5; ++n)
        node::imu::attitude.publish(attitude(n), n * 1000);
    a = in.update();
    CHECK(a && a->data.count == 5 && a->missed == 3);

    CHECK(slow.update(5000)->data.count == 5);
    node::imu::attitude.publish(attitude(6), 6000);
    CHECK(!slow.update(6000) && !slow.update(24'999));
    CHECK(slow.update(25'000)->data.count == 6);
}

void queues() {
    auto& out = node::control::event;
    auto& in = node::logger::event;
    CHECK(!in.next());
    for (std::uint32_t n = 1; n <= 4; ++n)
        out.publish({n, n * n, {}}, n);
    for (std::uint32_t n = 1; n <= 4; ++n) {
        const auto e = in.next();
        CHECK(e && e->data.number == n && e->data.square == n * n && e->missed == 0);
    }
    CHECK(!in.next());
    for (std::uint32_t n = 5; n <= 14; ++n)             // ten into a depth of four
        out.publish({n, n * n, {}}, n);
    auto e = in.next();
    CHECK(e && e->data.number == 11 && e->missed == 6);
    CHECK(in.next()->data.number == 12);
    // The other reader has its own place in the queue.
    e = node::commander::event.next();
    CHECK(e && e->data.number == 11 && e->missed == 10);
    while (in.next() || node::commander::event.next()) {
    }
}

// A writer that stops in the middle of a sample leaves the last one readable.
void half_written() {
    using Ring = bus::Ring<msg::Attitude, 2>;
    const auto ring = std::make_unique<Ring>();
    bus::StateReader<Ring> reader(*ring);
    ring->write(1, attitude(1), 1);
    ring->write(2, attitude(2), 2);
    const std::size_t slot = (sizeof(msg::Attitude) + 7) / 8 * 8 + 16;
    // Generation 3 goes into slot 1; the slots begin behind the head.
    auto* bytes = reinterpret_cast<unsigned char*>(ring.get());
    std::memset(bytes + 8 + slot, 0, 8);
    std::memset(bytes + 8 + slot + 8, 0xa5, slot - 8);
    CHECK(reader.latest()->data == attitude(2));

    // Memory that makes no sense gives nothing, and does not hang.
    for (std::size_t i = 0; i < sizeof(Ring); ++i)
        bytes[i] = static_cast<unsigned char>(i * 37 + 11);
    CHECK(!reader.latest());
    bus::QueueReader<Ring> queue(*ring);
    CHECK(!queue.next());
}

void services() {
    auto& client = node::commander::set_mode;           // 20 ms, 3 attempts, 2 open calls
    auto& server = node::control::set_mode;
    using Request = srv::SetMode::Request;
    const Request stab{Request::STAB, {}}, acro{Request::ACRO, {}};
    const auto ms = [](std::uint64_t n) { return n * 1000; };
    std::uint64_t t = ms(1000);

    CHECK(!client.poll(t) && !server.next(t));
    const auto one = client.call(stab, t);
    CHECK(one && node::control::signal.wait(0));
    auto in = server.next(t);
    CHECK(in && in->client == 0 && in->number == *one && in->body == stab && !server.next(t));
    CHECK(server.reply(*in, Status::done, {.changes = 1, .mode = 2, .padding_ = {}}, t));
    CHECK(node::commander::signal.wait(0));
    CHECK(!server.reply(*in, Status::done, {}, t));     // answered already
    auto out = client.poll(t);
    CHECK(out && out->number == *one && out->status == Status::done && out->body.changes == 1);
    CHECK(!client.poll(t + ms(500)));                   // closed: no timeout later

    // Slow work: the repeated request is not a second one, and the answer
    // reaches the call.
    const auto two = client.call(acro, t);
    in = server.next(t);
    CHECK(!client.poll(t + ms(20)));                    // sends again
    CHECK(!server.next(t + ms(20)));
    CHECK(server.reply(*in, Status::refused, {}, t + ms(21)));
    out = client.poll(t + ms(21));
    CHECK(out && out->number == *two && out->status == Status::refused);

    // The answer got lost (here: not read in time): it is given again.
    t += ms(100);
    const auto three = client.call(stab, t);
    in = server.next(t);
    CHECK(server.reply(*in, Status::done, {.changes = 3, .mode = 2, .padding_ = {}}, t));
    CHECK(!client.call(stab, t) == false);              // the second open call
    CHECK(!client.call(stab, t));                       // no third
    out = client.poll(t);
    CHECK(out && out->number == *three && out->body.changes == 3);
    // The other call stays unserved: sent at 0, 20 and 40 ms, given up at 60.
    CHECK(!client.poll(t + ms(20)) && !client.poll(t + ms(40)) && !client.poll(t + ms(59)));
    out = client.poll(t + ms(60));
    CHECK(out && out->number == *three + 1 && out->status == Status::timeout);
    // Nobody waits for it any more: the server does not carry it out.
    CHECK(!server.next(t + ms(61)));

    // An answer to a call given up is not taken for that of a later one.
    t += ms(200);
    const auto five = client.call(stab, t);
    const auto late = server.next(t);
    CHECK(late && late->number == *five);
    CHECK(!client.poll(t + ms(20)) && !client.poll(t + ms(40)));
    CHECK(client.poll(t + ms(60))->status == Status::timeout);
    const auto six = client.call(acro, t + ms(60)), seven = client.call(acro, t + ms(60));
    CHECK(six && seven);
    in = server.next(t + ms(60));
    CHECK(in && in->number == *six);
    in = server.next(t + ms(60));
    CHECK(in && in->number == *seven);
    CHECK(!server.reply(*late, Status::done, {}, t + ms(60)));
    CHECK(server.reply(*in, Status::done, {}, t + ms(60)));
    CHECK(client.poll(t + ms(60))->number == *seven);
    CHECK(!client.poll(t + ms(60)));
    // Leave nothing open for the threads.
    while (!client.poll(t += ms(20))) {
    }

    // Clients do not see each other's answers, and take turns.
    t += ms(200);
    CHECK(client.call(stab, t) && client.call(stab, t) && node::logger::set_mode.call(acro, t));
    CHECK(server.next(t)->client != server.next(t)->client);
    in = server.next(t);
    CHECK(in && !server.next(t));
    CHECK(!node::logger::set_mode.poll(t) && !client.poll(t));
    for (int left = 3; left;) {
        t += ms(20);
        left -= client.poll(t).has_value();
        left -= node::logger::set_mode.poll(t).has_value();
    }
}

void eigen() {
    msg::Attitude a;
    view(a.q) = Eigen::AngleAxisf(EIGEN_PI / 2, Eigen::Vector3f::UnitZ());
    view(a.rate) << 1, 2, 3;
    CHECK(a.rate.x == 1 && a.rate.z == 3 && a.q.w > 0.707f && a.q.z > 0.707f);
    CHECK(static_cast<void*>(view(a.rate).data()) == &a.rate);    // its own memory
    const auto& c = a;
    msg::Vector3f world;
    view(world) = view(c.q) * view(c.rate);
    CHECK(view(world).isApprox(Eigen::Vector3f(-2, 1, 3)));
    msg::Matrix3f m;
    view(m) = view(c.q).toRotationMatrix();
    CHECK(m.m[1] < -0.999f && m.m[3] > 0.999f);                   // by rows
}

// The writer never waits, the readers check every sample.
void threads() {
    constexpr std::uint64_t samples = 300'000;
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> seen{0}, events{0}, calls{0};
    const auto now = [] {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return std::uint64_t(t.tv_sec) * 1'000'000 + std::uint64_t(t.tv_nsec) / 1000;
    };
    std::jthread control([&] {
        std::uint64_t last = 0, count = 0;
        std::uint32_t event = 0, changes = 0;
        node::control::signal.attach();
        while (last < samples) {
            node::control::signal.wait(1000);
            if (const auto a = node::control::attitude.update()) {
                CHECK(a->data == attitude(a->data.count) && a->data.count > last);
                CHECK(count == 0 || a->missed == a->data.count - last - 1);
                last = a->data.count;
                ++count;
                ++event;
                node::control::event.publish({event, event * event, {}}, now());
            }
            while (const auto in = node::control::set_mode.next(now()))
                node::control::set_mode.reply(*in, Status::done, {++changes, in->body.mode, {}}, now());
        }
        seen = count;
        // Serve the last calls, then let the others end.
        for (const auto until = now() + 100'000; now() < until;) {
            node::control::signal.wait(1000);
            while (const auto in = node::control::set_mode.next(now()))
                node::control::set_mode.reply(*in, Status::done, {++changes, in->body.mode, {}}, now());
        }
        stop = true;
    });
    std::jthread logger([&] {
        std::uint32_t last = 0;
        while (!stop)
            while (const auto e = node::logger::event.next()) {
                const auto& d = e->data;
                CHECK(d.square == d.number * d.number);
                CHECK(last == 0 || d.number == last + 1 + e->missed);
                last = d.number;
                ++events;
            }
    });
    std::jthread commander([&] {
        std::uint32_t changes = 0;
        while (!stop) {
            const std::uint8_t mode = calls % 200;
            const auto number = node::commander::set_mode.call({mode, {}}, now());
            CHECK(number);
            for (;;) {
                node::commander::signal.wait(1000);
                if (const auto r = node::commander::set_mode.poll(now())) {
                    CHECK(r->number == *number);
                    if (r->status == Status::done) {
                        CHECK(r->body.mode == mode && r->body.changes > changes);
                        changes = r->body.changes;
                        ++calls;
                    } else {
                        CHECK(r->status == Status::timeout);
                    }
                    break;
                }
            }
        }
    });
    std::jthread imu([&] {
        for (std::uint64_t n = 1; n <= samples; ++n) {
            node::imu::attitude.publish(attitude(n), now());
            if (n % 64 == 0)
                std::this_thread::yield();
        }
    });
    imu.join();
    commander.join();
    logger.join();
    control.join();
    std::printf("threads: %llu states of %llu, %llu events, %llu calls\n", (unsigned long long)seen,
                (unsigned long long)samples, (unsigned long long)events, (unsigned long long)calls);
    CHECK(seen > 100 && events > 50 && calls > 50);
}

}  // namespace

int main() {
    states();
    queues();
    half_written();
    services();
    eigen();
    // What the first part left in the rings is not what the threads count.
    while (node::control::attitude.update() || node::logger::event.next()) {
    }
    threads();
    std::puts("bus: ok");
}
