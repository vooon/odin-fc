# SPDX-License-Identifier: Apache-2.0
"""Reads .msg and .srv files: the fixed-size part of ROS's format.

A line is `type name`, `type[N] name` or `type NAME=value`; # starts a
comment. The type is a basic one or another message. Strings and arrays of
variable length do not exist here.
"""

import re
import struct
from dataclasses import dataclass, field
from pathlib import Path

# ROS name: C++ type, size. A bool is a byte: another value than 0 or 1 in a
# C++ bool is undefined behaviour, and the bytes may come from elsewhere.
BASIC = {
    "bool": ("std::uint8_t", 1),
    "int8": ("std::int8_t", 1), "uint8": ("std::uint8_t", 1),
    "int16": ("std::int16_t", 2), "uint16": ("std::uint16_t", 2),
    "int32": ("std::int32_t", 4), "uint32": ("std::uint32_t", 4),
    "int64": ("std::int64_t", 8), "uint64": ("std::uint64_t", 8),
    "float32": ("float", 4), "float64": ("double", 8),
}

CPP_WORDS = set("""alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t
char16_t char32_t class compl concept const consteval constexpr constinit const_cast continue
contract_assert co_await co_return co_yield decltype default delete do double dynamic_cast else enum
explicit export extern false float for friend goto if inline int long mutable namespace new noexcept
not not_eq nullptr operator or or_eq private protected public register reinterpret_cast requires
return short signed sizeof static static_assert static_cast struct switch template this thread_local
throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor
xor_eq""".split())

TYPE_NAME = re.compile(r"[A-Z][A-Za-z0-9]*\Z")
FIELD_NAME = re.compile(r"[a-z][a-z0-9]*(_[a-z0-9]+)*\Z")
CONSTANT_NAME = re.compile(r"[A-Z][A-Z0-9]*(_[A-Z0-9]+)*\Z")
FIELD = re.compile(r"([A-Za-z][A-Za-z0-9]*)(?:\[(.*?)\])?\s+([A-Za-z_]\w*)\Z")
CONSTANT = re.compile(r"([a-z][a-z0-9]*)\s+(\w+)\s*=\s*(\S+)\Z")
MAX_SIZE = 4096


class Error(Exception):
    """A mistake in a definition file; the text names the place."""


@dataclass
class Field:
    type: str
    count: int | None                               # None: not an array
    name: str
    where: str
    offset: int = 0


@dataclass
class Constant:
    type: str
    name: str
    value: str                                      # as C++ wants it


@dataclass
class Message:
    name: str
    where: str
    comment: list[str] = field(default_factory=list)
    fields: list[Field] = field(default_factory=list)   # by size once laid out
    constants: list[Constant] = field(default_factory=list)
    size: int = 0
    align: int = 0
    padding: int = 0                                # bytes at the end

    def signature(self):
        """What both sides have to agree on."""
        return [self.name, self.size,
                [[f.type, f.count, f.name, f.offset] for f in self.fields],
                [[c.type, c.name, c.value] for c in self.constants]]


def check_name(name, pattern, what, where):
    if not isinstance(name, str) or not pattern.match(name):
        raise Error(f"{where}: {name!r} is no name for a {what}")
    if name in CPP_WORDS:
        raise Error(f"{where}: {name!r} is a word of C++")


def _constant(type_, name, text, where):
    if type_ not in BASIC:
        raise Error(f"{where}: a constant cannot be a {type_}")
    check_name(name, CONSTANT_NAME, "constant", where)
    size = BASIC[type_][1]
    try:
        if type_.startswith("float"):
            number = float(text)
            if number != number or number in (float("inf"), float("-inf")):
                raise ValueError
            struct.pack("<f" if size == 4 else "<d", number)
            return Constant(type_, name, repr(number) + ("f" if size == 4 else ""))
        if type_ == "bool":
            return Constant(type_, name, {"true": "1", "false": "0", "1": "1", "0": "0"}[text.lower()])
        number = int(text, 0)
    except (ValueError, KeyError, OverflowError):
        raise Error(f"{where}: {text!r} is no {type_}") from None
    signed = type_.startswith("int")
    low = -(1 << (8 * size - 1)) if signed else 0
    high = (1 << (8 * size - int(signed))) - 1
    if not low <= number <= high:
        raise Error(f"{where}: {text} does not fit into {type_}")
    # The smallest int64 has no literal of its own in C++.
    if number == -(1 << 63):
        return Constant(type_, name, f"{number + 1} - 1")
    return Constant(type_, name, f"{number}{'' if signed else 'u'}")


def _parse(name, lines, path, first_line=1):
    m = Message(name, str(path))
    seen = set()
    body = False
    for number, raw in enumerate(lines, first_line):
        where = f"{path}:{number}"
        line, _, comment = raw.partition("#")
        line = line.strip()
        if not line and not body and comment:
            m.comment.append(comment.strip())
        if not line:
            continue
        body = True
        if hit := CONSTANT.match(line):
            item = _constant(*hit.groups(), where)
            m.constants.append(item)
        elif hit := FIELD.match(line):
            type_, count, field_name = hit.groups()
            check_name(field_name, FIELD_NAME, "field", where)
            if type_ in ("string", "wstring"):
                raise Error(f"{where}: strings have no fixed size; use uint8[N]")
            if count is not None:
                if not count.isascii() or not count.isdigit() or not 1 <= int(count) <= MAX_SIZE:
                    raise Error(f"{where}: an array needs a fixed length from 1 to {MAX_SIZE}")
                count = int(count)
            item = Field(type_, count, field_name, where)
            m.fields.append(item)
        else:
            raise Error(f"{where}: cannot read {line!r}")
        if item.name in seen:
            raise Error(f"{where}: {item.name} is there twice")
        seen.add(item.name)
    return m


def _lay_out(name, messages, active=()):
    m = messages[name]
    if m.align:
        return
    if name in active:
        raise Error(f"{m.where}: {' in '.join((name, *reversed(active)))}: a message cannot contain itself")
    sizes = {}
    for f in m.fields:
        if f.type in BASIC:
            size = align = BASIC[f.type][1]
        elif f.type in messages:
            _lay_out(f.type, messages, (*active, name))
            size, align = messages[f.type].size, messages[f.type].align
        else:
            raise Error(f"{f.where}: no type {f.type}")
        sizes[f.name] = size * (f.count or 1), align
    m.align = max((a for _, a in sizes.values()), default=1)
    # Largest first leaves no holes. Fields of one size keep their order.
    m.fields.sort(key=lambda f: -sizes[f.name][1])
    offset = 0
    for f in m.fields:
        size, align = sizes[f.name]
        assert offset % align == 0
        f.offset = offset
        offset += size
    m.padding = -offset % m.align
    m.size = offset + m.padding
    if m.size > MAX_SIZE:
        raise Error(f"{m.where}: {m.size} bytes, more than {MAX_SIZE}")


def _files(directories, suffix):
    found = {}
    for directory in directories:
        if not Path(directory).is_dir():
            raise Error(f"{directory}: no such directory")
        for path in sorted(Path(directory).glob(f"*{suffix}")):
            check_name(path.stem, TYPE_NAME, "message", path)
            if path.stem in found:
                raise Error(f"{path}: {path.stem} is also in {found[path.stem]}")
            found[path.stem] = path
    return found


def _read(path):
    try:
        return path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as e:
        raise Error(f"{path}: {e}") from None


def _pad_to_word(m):
    """A message on a topic is moved in words of eight bytes."""
    extra = -m.size % 8 if m.size else 8
    m.padding += extra
    m.size += extra


def load_messages(directories):
    messages = {name: _parse(name, _read(path), path)
                for name, path in _files(directories, ".msg").items()}
    for name in messages:
        _lay_out(name, messages)
    return messages


def load_services(directories, messages):
    """Name to (request, response)."""
    services = {}
    for name, path in _files(directories, ".srv").items():
        if name in messages:
            raise Error(f"{path}: there is a message {name} too")
        lines = _read(path)
        cuts = [i for i, line in enumerate(lines) if line.partition("#")[0].strip() == "---"]
        if len(cuts) != 1:
            raise Error(f"{path}: needs one line '---' between request and response")
        parts = {"Request": _parse("Request", lines[:cuts[0]], path),
                 "Response": _parse("Response", lines[cuts[0] + 1:], path, cuts[0] + 2)}
        for part, m in parts.items():
            _lay_out(part, {**messages, part: m})
            _pad_to_word(m)
        services[name] = parts["Request"], parts["Response"]
    return services
