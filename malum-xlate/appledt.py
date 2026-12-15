#!/usr/bin/env python3
"""Read, edit and write Apple's flattened DeviceTree (the format iBoot hands to XNU).

Node: u32 nProperties, u32 nChildren, properties, then child nodes.
Property: char name[32], u32 length (bit 31 = iBoot placeholder), value padded to 4 bytes.

Nodes are keyed by path ("/device-tree/arm-io/uart0"), built from each node's "name" property.
Usage: appledt.py DeviceTree.bin  (prints every node and property)
"""
from __future__ import annotations

import re
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

PROP_NAME_LEN = 32
PLACEHOLDER = 0x80000000


@dataclass
class Property:
    name: str
    value: bytes
    placeholder: bool = False


class DeviceTree:
    def __init__(self, blob: bytes) -> None:
        self.nodes: dict[str, dict[str, Property]] = {}
        self.children: dict[str, list[str]] = {}
        self.root, end = self._parse(blob, 0, "")
        if end != len(blob) and any(blob[end:]):
            raise ValueError(f"trailing data after DeviceTree at {end:#x}")

    def _parse(self, blob: bytes, pos: int, parent: str) -> tuple[str, int]:
        if pos + 8 > len(blob):
            raise ValueError(f"truncated node header at {pos:#x}")
        nprops, nchildren = struct.unpack_from("<2I", blob, pos)
        pos += 8
        props: dict[str, Property] = {}
        for _ in range(nprops):
            if pos + PROP_NAME_LEN + 4 > len(blob):
                raise ValueError(f"truncated property at {pos:#x}")
            name = blob[pos : pos + PROP_NAME_LEN].split(b"\0", 1)[0].decode("latin1")
            (raw_len,) = struct.unpack_from("<I", blob, pos + PROP_NAME_LEN)
            pos += PROP_NAME_LEN + 4
            length = raw_len & ~PLACEHOLDER
            if pos + length > len(blob):
                raise ValueError(f"property {name!r} value exceeds blob at {pos:#x}")
            if name in props:
                raise ValueError(f"duplicate property {name!r} under {parent!r}")
            props[name] = Property(name, blob[pos : pos + length], bool(raw_len & PLACEHOLDER))
            pos += (length + 3) & ~3

        node_name = props["name"].value.split(b"\0", 1)[0].decode("latin1") if "name" in props else ""
        path = f"{parent}/{node_name}"
        n = 2
        while path in self.nodes:  # sibling nodes may share a name
            path = f"{parent}/{node_name}#{n}"
            n += 1
        self.nodes[path] = props
        self.children[path] = []
        if parent:
            self.children[parent].append(path)
        for _ in range(nchildren):
            _, pos = self._parse(blob, pos, path)
        return path, pos

    def _node(self, path: str) -> dict[str, Property]:
        if path not in self.nodes:
            raise KeyError(f"no DeviceTree node {path}")
        return self.nodes[path]

    def get(self, path: str, name: str) -> bytes:
        return self._node(path)[name].value

    def set(self, path: str, name: str, value: bytes) -> None:
        """Create or replace a property on an existing node."""
        self._node(path)[name] = Property(name, bytes(value))

    put = set

    def set_u32(self, path: str, name: str, value: int) -> None:
        self.set(path, name, struct.pack("<I", value))

    def put_u64(self, path: str, name: str, value: int) -> None:
        self.set(path, name, struct.pack("<Q", value))

    def resolve_placeholders(self) -> list[str]:
        """Do iBoot's job for placeholder properties: XNU would misread their flagged lengths.

        "macaddr/..." becomes 6 zero bytes, a directive ending in a size ("syscfg/KEY/0x20")
        becomes that many zero bytes, and anything else is removed. Returns a log of changes.
        """
        log = []
        for path, props in self.nodes.items():
            for name in [n for n, p in props.items() if p.placeholder]:
                directive = props[name].value.split(b"\0", 1)[0].decode("latin1")
                size = re.search(r"/(0x[0-9a-fA-F]+|\d+)$", directive)
                if directive.startswith("macaddr/"):
                    props[name] = Property(name, bytes(6))
                    log.append(f"{path}:{name} {directive!r} -> 6 zero bytes")
                elif size:
                    n = int(size.group(1), 0)
                    props[name] = Property(name, bytes(n))
                    log.append(f"{path}:{name} {directive!r} -> {n} zero bytes")
                else:
                    del props[name]
                    log.append(f"{path}:{name} {directive!r} -> removed")
        return log

    def serialize(self) -> bytes:
        out = bytearray()
        self._emit(self.root, out)
        return bytes(out)

    def _emit(self, path: str, out: bytearray) -> None:
        props = self.nodes[path]
        kids = self.children.get(path, [])
        out += struct.pack("<2I", len(props), len(kids))
        for p in props.values():
            name = p.name.encode("latin1")
            if len(name) >= PROP_NAME_LEN:
                raise ValueError(f"property name too long: {p.name!r}")
            if len(p.value) & PLACEHOLDER:
                raise ValueError(f"property {p.name!r} too large")
            out += name.ljust(PROP_NAME_LEN, b"\0")
            out += struct.pack("<I", len(p.value) | (PLACEHOLDER if p.placeholder else 0))
            out += p.value + bytes(-len(p.value) & 3)
        for kid in kids:
            self._emit(kid, out)


def _fmt(p: Property) -> str:
    v = p.value
    text = v.rstrip(b"\0")
    if text and all(32 <= c < 127 or c == 0 for c in text):
        shown = repr(text.decode("latin1"))
    elif len(v) in (4, 8):
        shown = hex(int.from_bytes(v, "little"))
    else:
        shown = v[:32].hex() + ("..." if len(v) > 32 else "")
    return f"{p.name} [{len(v)}]{' PLACEHOLDER' if p.placeholder else ''} = {shown}"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(f"usage: {sys.argv[0]} DeviceTree.bin")
    blob = Path(sys.argv[1]).read_bytes()
    dt = DeviceTree(blob)
    for path, props in dt.nodes.items():
        print(path)
        for p in props.values():
            print(f"    {_fmt(p)}")
    same = dt.serialize() == blob[: len(dt.serialize())]
    print(f"# {len(dt.nodes)} nodes, round-trip {'identical' if same else 'DIFFERS'}", file=sys.stderr)
