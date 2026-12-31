// SPDX-License-Identifier: Apache-2.0
//
// Services: a request and, later, its answer. There is no call that waits.
// Below it are two queues per client, so nothing here knows where the other
// side runs.
//
// A request not answered in time is sent again under the same number. The
// server remembers what it did for a number, so work is done once however
// often the request arrives, and a request that has waited longer than the
// client would is dropped: nobody wants to be armed by an order from
// yesterday. `timeout` means that the outcome is unknown, not that nothing
// happened.

#pragma once

#include <utility>

#include "odin/bus/topic.hpp"

namespace odin::bus {

enum class Status : std::uint32_t { done = 0, refused = 1, busy = 2, failed = 3, timeout = 4 };

template <Message T>
struct Call {
    std::uint32_t session;                          // changes when the client restarts
    std::uint32_t number;
    T body;
};

template <Message T>
struct Answer {
    std::uint32_t session;
    std::uint32_t number;
    Status status;
    std::uint32_t reserved;
    T body;
};

template <Message Request, Message Response, std::size_t Depth>
struct Service {
    using request_type = Request;
    using response_type = Response;
    static constexpr std::size_t depth = Depth;
    using Requests = Ring<Call<Request>, Depth + 1>;
    using Answers = Ring<Answer<Response>, Depth + 1>;
    struct Channel {                                // one per client
        Requests requests;
        Answers answers;
    };
};

template <class Service, class Signal, std::uint64_t TimeoutUs, unsigned Attempts>
class Client {
    static_assert(Attempts >= 1);
    using Request = typename Service::request_type;
    using Response = typename Service::response_type;

public:
    struct Result {
        std::uint32_t number;
        Status status;
        Response body;                              // means something if status is done
    };

    constexpr Client(typename Service::Channel& channel, Signal& server)
        : requests_(channel.requests, {&server}), answers_(channel.answers) {}

    // The number of the call, or nothing while `depth` calls are open.
    std::optional<std::uint32_t> call(const Request& request, std::uint64_t now_us) {
        // The slot is that of the call `depth` numbers ago: open numbers never
        // span more than what the server remembers.
        Open& open = open_[next_ % Service::depth];
        if (open.attempts_left)
            return std::nullopt;
        open = {{session, next_, request}, now_us, Attempts};
        send(open, now_us);
        return next_++;
    }

    // An answer or a timeout, one per open call. To be called regularly while
    // calls are open: it also sends again.
    std::optional<Result> poll(std::uint64_t now_us) {
        while (auto answer = answers_.next()) {
            const auto& a = answer->data;
            Open& open = open_[a.number % Service::depth];
            if (a.session != session || !open.attempts_left || a.number != open.call.number)
                continue;                           // of a call given up
            open.attempts_left = 0;
            return Result{a.number, a.status, a.body};
        }
        for (Open& open : open_) {
            if (!open.attempts_left || elapsed(now_us, open.sent_us) < TimeoutUs)
                continue;
            if (open.attempts_left > 1) {
                --open.attempts_left;
                send(open, now_us);
                continue;
            }
            open.attempts_left = 0;
            return Result{open.call.number, Status::timeout, {}};
        }
        return std::nullopt;
    }

private:
    // Both sides start together inside one program.
    static constexpr std::uint32_t session = 0;

    struct Open {
        Call<Request> call{};
        std::uint64_t sent_us = 0;
        unsigned attempts_left = 0;                 // counts the one under way; 0: closed
    };
    void send(Open& open, std::uint64_t now_us) {
        open.sent_us = now_us;
        requests_.publish(open.call, now_us);
    }

    Writer<typename Service::Requests, Signal, 1> requests_;
    QueueReader<typename Service::Answers> answers_;
    std::array<Open, Service::depth> open_{};
    std::uint32_t next_ = 1;
};

template <class Service, class Signal, std::uint64_t TimeoutUs, std::size_t Clients>
class Server {
    using Request = typename Service::request_type;
    using Response = typename Service::response_type;

public:
    // Keep it until the work is done and hand it to reply().
    struct Incoming {
        std::size_t client;                         // in the order of the wiring file
        std::uint32_t number;
        Request body;
    };

    struct Link {
        typename Service::Channel* channel;
        Signal* client;
    };
    constexpr explicit Server(const std::array<Link, Clients>& links)
        : Server(links, std::make_index_sequence<Clients>()) {}

    // The next request that has not been seen before.
    std::optional<Incoming> next(std::uint64_t now_us) {
        for (std::size_t i = 0; i < Clients; ++i) {
            const std::size_t client = (turn_ + i) % Clients;
            Port& port = ports_[client];
            while (auto call = port.requests.next()) {
                if (elapsed(now_us, call->time_us) > TimeoutUs)
                    continue;
                if (accept(port, call->data, now_us)) {
                    turn_ = (client + 1) % Clients; // no client keeps out the others
                    return Incoming{client, call->data.number, call->data.body};
                }
            }
        }
        return std::nullopt;
    }

    // False if the client has given up on the call and moved on.
    bool reply(const Incoming& to, Status status, const Response& body, std::uint64_t now_us) {
        if (to.client >= Clients)
            return false;
        Port& port = ports_[to.client];
        Done& done = port.done[to.number % Service::depth];
        if (done.state != State::working || done.answer.number != to.number)
            return false;
        done.answer.status = status;
        done.answer.body = body;
        done.state = State::answered;
        port.answers.publish(done.answer, now_us);
        return true;
    }

private:
    enum class State : std::uint8_t { empty, working, answered };
    struct Done {
        State state = State::empty;
        Answer<Response> answer{};
    };
    struct Port {
        constexpr explicit Port(const Link& link)
            : requests(link.channel->requests), answers(link.channel->answers, {link.client}) {}
        QueueReader<typename Service::Requests> requests;
        Writer<typename Service::Answers, Signal, 1> answers;
        std::array<Done, Service::depth> done{};
        std::uint32_t session = 0;
    };

    template <std::size_t... I>
    constexpr Server(const std::array<Link, Clients>& links, std::index_sequence<I...>)
        : ports_{Port(links[I])...} {}

    bool accept(Port& port, const Call<Request>& call, std::uint64_t now_us) {
        if (call.session != port.session) {
            port.session = call.session;
            port.done = {};
        }
        Done& done = port.done[call.number % Service::depth];
        if (done.state != State::empty) {
            if (call.number == done.answer.number) {
                if (done.state == State::answered)
                    port.answers.publish(done.answer, now_us);
                return false;
            }
            if (call.number < done.answer.number)
                return false;
        }
        done = {State::working, {call.session, call.number, Status::failed, 0, {}}};
        return true;
    }

    std::array<Port, Clients> ports_;
    std::size_t turn_ = 0;
};

}  // namespace odin::bus
