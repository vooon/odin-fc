# SPDX-License-Identifier: Apache-2.0
"""Reads the wiring file: who writes a topic, who reads it, where they run."""

from dataclasses import dataclass, field

import yaml

from .messages import FIELD_NAME, Error, check_name

KINDS = ("freertos", "linux")
MAX_DEPTH = 64


@dataclass
class Node:
    name: str
    domain: str
    program: str                                    # a process, or the whole firmware


@dataclass
class Reader:
    node: str
    wake: bool = False
    max_rate: float | None = None                   # Hz


@dataclass
class Topic:
    name: str
    msg: str
    writer: str
    readers: list[Reader]
    depth: int | None = None                        # None: a state


@dataclass
class Service:
    name: str
    srv: str
    server: str
    clients: list[str]
    depth: int
    timeout_us: int
    attempts: int


@dataclass
class Wiring:
    path: str
    domains: dict[str, str] = field(default_factory=dict)   # name: kind
    nodes: dict[str, Node] = field(default_factory=dict)
    topics: dict[str, Topic] = field(default_factory=dict)
    services: dict[str, Service] = field(default_factory=dict)

    def programs(self):
        """Name to kind."""
        return {n.program: self.domains[n.domain] for n in self.nodes.values()}

    def links(self):
        """(name, one node, the other) of every connection."""
        for t in self.topics.values():
            for r in t.readers:
                yield t.name, t.writer, r.node
        for s in self.services.values():
            for c in s.clients:
                yield s.name, c, s.server

    def transport(self, a, b):
        a, b = self.nodes[a], self.nodes[b]
        if a.program == b.program:
            return "program"
        return "processes" if a.domain == b.domain else "cores"


class _Loader(yaml.SafeLoader):
    """YAML that does not take the last of two equal keys in silence: that
    would hide a topic with two writers."""


def _mapping(loader, node):
    seen = set()
    for key, _ in node.value:
        if not isinstance(key, yaml.ScalarNode):
            raise yaml.constructor.ConstructorError(None, None, "a key must be a word", key.start_mark)
        if key.value in seen:
            raise yaml.constructor.ConstructorError(
                None, None, f"{key.value!r} is there twice", key.start_mark)
        seen.add(key.value)
    return yaml.SafeLoader.construct_mapping(loader, node, deep=True)


_Loader.add_constructor(yaml.resolver.BaseResolver.DEFAULT_MAPPING_TAG, _mapping)


def _table(value, where, required=(), optional=None):
    """A mapping; with `optional` given, one with these keys only."""
    if not isinstance(value, dict):
        raise Error(f"{where}: expected 'key: value' pairs")
    for key in required:
        if key not in value:
            raise Error(f"{where}: {key!r} is missing")
    if optional is not None:
        for key in value:
            if key not in required and key not in optional:
                raise Error(f"{where}: unknown key {key!r}")
    return value


def _number(value, low, high, where, whole=True):
    good = isinstance(value, int) or not whole and isinstance(value, float)
    if not good or isinstance(value, bool) or not low <= value <= high:
        raise Error(f"{where}: expected a number from {low} to {high}, not {value!r}")
    return value


def _known(name, names, what, where):
    if not isinstance(name, str) or name not in names:
        raise Error(f"{where}: no {what} {name!r}")
    return name


def _reader(node, how, where):
    if how in ("wake", "poll"):
        return Reader(node, wake=how == "wake")
    if isinstance(how, dict):
        _table(how, where, ("max_rate",), ())
        return Reader(node, max_rate=_number(how["max_rate"], 0.001, 1e6, where, whole=False))
    raise Error(f"{where}: expected wake, poll or {{max_rate: <Hz>}}")


def load_wiring(path, messages, services):
    try:
        with open(path, encoding="utf-8") as f:
            root = yaml.load(f, _Loader)
    except (OSError, UnicodeDecodeError, yaml.YAMLError) as e:
        raise Error(f"{path}: {' '.join(str(e).split())}") from None
    _table(root, path, ("version", "domains", "nodes"), ("topics", "services"))
    if root["version"] != 1 or isinstance(root["version"], bool):
        raise Error(f"{path}: version must be 1")
    w = Wiring(str(path))

    for name, d in _table(root["domains"], f"{path}: domains").items():
        where = f"{path}: domain {name}"
        check_name(name, FIELD_NAME, "domain", where)
        _table(d, where, ("kind",), ())
        w.domains[name] = _known(d["kind"], KINDS, "kind of domain", where)

    for name, n in _table(root["nodes"], f"{path}: nodes").items():
        where = f"{path}: node {name}"
        check_name(name, FIELD_NAME, "node", where)
        _table(n, where, ("domain",), ("process",))
        domain = _known(n["domain"], w.domains, "domain", where)
        if w.domains[domain] == "linux":
            program = n.get("process", name)
            check_name(program, FIELD_NAME, "process", where)
        elif "process" in n:
            raise Error(f"{where}: only a Linux domain has processes")
        else:
            program = domain
        for other in w.nodes.values():
            if other.program == program and other.domain != domain:
                raise Error(f"{where}: program {program} is already in domain {other.domain}")
        w.nodes[name] = Node(name, domain, program)

    for name, t in _table(root.get("topics", {}), f"{path}: topics").items():
        where = f"{path}: topic {name}"
        check_name(name, FIELD_NAME, "topic", where)
        if name == "signal":
            raise Error(f"{where}: every node has a 'signal' already")
        _table(t, where, ("msg", "kind", "from", "to"), ("depth",))
        queue = _known(t["kind"], ("state", "queue"), "kind of topic", where) == "queue"
        if queue != ("depth" in t):
            raise Error(f"{where}: a queue needs a depth, a state has none")
        writer = _known(t["from"], w.nodes, "node", where)
        readers = []
        for node, how in _table(t["to"], where).items():
            _known(node, w.nodes, "node", where)
            if node == writer:
                raise Error(f"{where}: {node} reads what it writes")
            readers.append(_reader(node, how, f"{where}, reader {node}"))
            if queue and readers[-1].max_rate:
                raise Error(f"{where}: max_rate would lose samples of a queue")
        if not readers:
            raise Error(f"{where}: nobody reads it")
        w.topics[name] = Topic(name, _known(t["msg"], messages, "message", where), writer, readers,
                               _number(t["depth"], 1, MAX_DEPTH, where) if queue else None)

    for name, s in _table(root.get("services", {}), f"{path}: services").items():
        where = f"{path}: service {name}"
        check_name(name, FIELD_NAME, "service", where)
        if name in w.topics or name == "signal":
            raise Error(f"{where}: that name is taken")
        _table(s, where, ("srv", "server", "clients", "timeout_ms"), ("depth", "attempts"))
        server = _known(s["server"], w.nodes, "node", where)
        clients = s["clients"]
        if not isinstance(clients, list) or not clients:
            raise Error(f"{where}: clients must be a list of nodes")
        for i, c in enumerate(clients):
            _known(c, w.nodes, "node", where)
            if c == server or c in clients[:i]:
                raise Error(f"{where}: {c} cannot be a client (again)")
        w.services[name] = Service(
            name, _known(s["srv"], services, "service definition", where), server, clients,
            _number(s.get("depth", 1), 1, MAX_DEPTH, where),
            _number(s["timeout_ms"], 1, 3_600_000, where) * 1000,
            _number(s.get("attempts", 3), 1, 100, where))

    for node in w.nodes:
        if not any(node in (a, b) for _, a, b in w.links()):
            raise Error(f"{path}: node {node} has no connection")
    return w
