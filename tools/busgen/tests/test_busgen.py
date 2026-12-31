# SPDX-License-Identifier: Apache-2.0
"""Definitions that have to be read right, and mistakes that have to be found."""

import tempfile
import unittest
from pathlib import Path

from odin_busgen import Error, load_messages, load_services, load_wiring
from odin_busgen.cpp import generate, mermaid, schema_hash

WIRING = """
version: 1
domains: {rt: {kind: freertos}, linux: {kind: linux}}
nodes: {a: {domain: rt}, b: {domain: rt}, c: {domain: linux}, d: {domain: linux}}
topics:
  one: {msg: M, kind: state, from: a, to: {b: wake, c: {max_rate: 50}}}
  two: {msg: M, kind: queue, depth: 3, from: c, to: {d: poll}}
services:
  ask: {srv: S, server: b, clients: [a, c], timeout_ms: 5}
"""


class Case(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.dir = Path(directory.name)

    def messages(self, **files):
        for path in self.dir.glob("*.msg"):
            path.unlink()
        for name, text in files.items():
            (self.dir / f"{name}.msg").write_text(text)
        return load_messages([self.dir])

    def load(self, wiring=WIRING, message="uint8 x", service="uint8 x\n---\nuint8 y"):
        messages = self.messages(M=message)
        (self.dir / "S.srv").write_text(service)
        services = load_services([self.dir], messages)
        (self.dir / "w.yaml").write_text(wiring)
        return messages, services, load_wiring(self.dir / "w.yaml", messages, services)


class Messages(Case):
    def test_layout(self):
        m = self.messages(P="float32 x\nfloat32 y\nfloat32 z", M="uint8 a\nP p\nfloat64 t\nP[2] q\nint16 b")["M"]
        self.assertEqual([(f.name, f.offset) for f in m.fields],
                         [("t", 0), ("p", 8), ("q", 20), ("b", 44), ("a", 46)])
        self.assertEqual((m.size, m.align, m.padding), (48, 8, 1))

    def test_constants(self):
        m = self.messages(M="int8 LOW=-128\nuint8 HEX = 0xff\nfloat32 HALF=0.5\nbool YES=true # why not\nuint8 x")["M"]
        self.assertEqual([c.value for c in m.constants], ["-128", "255u", "0.5f", "1"])

    def test_mistakes(self):
        for text, reason in {
            "string s": "fixed size", "uint8[] x": "fixed length", "uint8[<=4] x": "fixed length",
            "uint8[0] x": "fixed length", "uint8[99999] x": "fixed length", "Nope x": "no type", "M x": "itself",
            "uint8 x\nuint8 x": "twice", "uint8 class": "word of C\\+\\+", "uint8 Bad": "no name",
            "uint8 x y": "cannot read", "uint8 BIG=256": "does not fit", "uint8 NEG=-1": "does not fit",
            "float32 F=nan": "is no float32", "float32 F=1e99": "is no float32", "uint8 low=1": "no name",
            "uint64[600] x": "more than",
        }.items():
            with self.subTest(text), self.assertRaisesRegex(Error, reason):
                self.messages(M=text)
        with self.assertRaisesRegex(Error, "itself"):
            self.messages(M="N n", N="M m")

    def test_service(self):
        for text in ("uint8 x", "---\n---"):
            with self.subTest(text), self.assertRaisesRegex(Error, "one line '---'"):
                self.load(service=text)


class Wirings(Case):
    def test_good(self):
        _, _, w = self.load()
        self.assertEqual(w.programs(), {"rt": "freertos", "c": "linux", "d": "linux"})
        self.assertEqual([w.transport(a, b) for _, a, b in w.links()],
                         ["program", "cores", "processes", "program", "cores"])

    def test_mistakes(self):
        for old, new, reason in (
            ("version: 1", "version: 2", "version"),
            ("from: a", "from: x", "no node 'x'"),
            ("msg: M", "msg: X", "no message 'X'"),
            ("b: wake", "x: wake", "no node 'x'"),
            ("b: wake", "a: wake", "reads what it writes"),
            ("b: wake", "b: always", "expected wake"),
            ("{b: wake, c: {max_rate: 50}}", "{}", "nobody reads"),
            ("{max_rate: 50}", "{max_rate: 0}", "expected a number"),
            ("d: poll", "d: {max_rate: 5}", "lose samples"),
            ("depth: 3, ", "", "needs a depth"),
            ("depth: 3", "depth: 0", "expected a number"),
            ("depth: 3", "depth: yes", "expected a number"),
            ("kind: state", "kind: state, depth: 2", "has none"),
            ("kind: state", "kind: state, colour: 2", "unknown key 'colour'"),
            ("  two: ", "  one: ", "'one' is there twice"),
            ("  two: ", "  signal: ", "already"),
            ("  ask: ", "  one: ", "name is taken"),
            ("[a, c]", "[a, b]", "cannot be a client"),
            ("[a, c]", "[a, a]", "cannot be a client"),
            ("[a, c]", "a", "must be a list"),
            ("srv: S", "srv: M", "no service definition"),
            ("d: {domain: linux}", "d: {domain: moon}", "no domain 'moon'"),
            ("a: {domain: rt}", "a: {domain: rt, process: p}", "only a Linux"),
            ("d: {domain: linux}", "d: {domain: linux}, e: {domain: linux}", "node e has no connection"),
        ):
            self.assertIn(old, WIRING)
            with self.subTest(new), self.assertRaisesRegex(Error, reason):
                self.load(WIRING.replace(old, new, 1))
        for text in ("", "- 1", "a: [", "? [1]\n: 2"):
            with self.subTest(text), self.assertRaises(Error):
                self.load(text)

    def test_hash(self):
        base = schema_hash(*self.load())
        self.assertEqual(base, schema_hash(*self.load(WIRING + "# note", "uint8 x   # note")))
        for other in (self.load(message="int8 x"), self.load(service="uint8 x\n---\nuint8 z"),
                      self.load(WIRING.replace("depth: 3", "depth: 4"))):
            self.assertNotEqual(base, schema_hash(*other))

    def test_output(self):
        loaded = self.load()
        self.assertEqual(generate(*loaded), generate(*self.load()))
        with self.assertRaisesRegex(Error, "between cores is not built yet"):
            generate(*loaded, "rt")
        with self.assertRaisesRegex(Error, "no program 'x'"):
            generate(*loaded, "x")
        self.assertIn('a -->|"one"| b', mermaid(loaded[2]))


if __name__ == "__main__":
    unittest.main()
