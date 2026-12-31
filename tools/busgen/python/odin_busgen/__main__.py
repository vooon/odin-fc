# SPDX-License-Identifier: Apache-2.0
"""Command line: odin-busgen check|cpp|mermaid."""

import argparse
import sys
from pathlib import Path

from . import Error, load_messages, load_services, load_wiring
from .cpp import HEAD, generate, mermaid


def _write_all(directory, files):
    """Leaves files alone that would not change, so that nothing is rebuilt."""
    for name, text in files.items():
        path = Path(directory, name)
        if path.is_file() and path.read_text(encoding="utf-8") == text:
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    for path in Path(directory, "odin/node").glob("*.hpp"):
        if f"odin/node/{path.name}" not in files and path.read_text(encoding="utf-8").startswith(HEAD):
            path.unlink()


def main(argv=None):
    ap = argparse.ArgumentParser(prog="odin-busgen", description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)
    commands = {
        "check": sub.add_parser("check", help="read everything and report mistakes"),
        "cpp": sub.add_parser("cpp", help="write the headers of one program"),
        "mermaid": sub.add_parser("mermaid", help="draw the wiring"),
    }
    for p in commands.values():
        p.add_argument("wiring")
        p.add_argument("--msg", action="append", default=[], metavar="DIR", help="directory with .msg files")
        p.add_argument("--srv", action="append", default=[], metavar="DIR", help="directory with .srv files")
    commands["cpp"].add_argument("-o", "--output", required=True, metavar="DIR")
    which = commands["cpp"].add_mutually_exclusive_group(required=True)
    which.add_argument("--program", help="a process, or a FreeRTOS domain")
    which.add_argument("--one-program", action="store_true",
                       help="all nodes in one Linux program, for simulation and tests")
    args = ap.parse_args(argv)
    try:
        messages = load_messages(args.msg)
        services = load_services(args.srv, messages)
        wiring = load_wiring(args.wiring, messages, services)
        if args.cmd == "cpp":
            _write_all(args.output, generate(messages, services, wiring, args.program))
        elif args.cmd == "mermaid":
            sys.stdout.write(mermaid(wiring))
    except Error as e:
        sys.exit(f"odin-busgen: {e}")


if __name__ == "__main__":
    main()
