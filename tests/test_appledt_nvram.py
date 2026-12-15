#!/usr/bin/env python3
"""Deterministic unit tests for malum-xlate/appledt.py and malum-xlate/nvram.py."""
from __future__ import annotations

import struct
import sys
import unittest
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "malum-xlate"))

import appledt  # noqa: E402
import nvram  # noqa: E402


def prop(name: str, value: bytes, placeholder: bool = False) -> bytes:
    length = len(value) | (appledt.PLACEHOLDER if placeholder else 0)
    return name.encode().ljust(32, b"\0") + struct.pack("<I", length) + value + bytes(-len(value) & 3)


def node(props: list[bytes], kids: list[bytes] = ()) -> bytes:
    return struct.pack("<2I", len(props), len(kids)) + b"".join(props) + b"".join(kids)


def sample_dt() -> bytes:
    uart = node([prop("name", b"uart0\0"), prop("reg", struct.pack("<2Q", 0x1000, 0x100))])
    dup = node([prop("name", b"cpu\0")])
    arm_io = node([prop("name", b"arm-io\0"), prop("ranges", bytes(24))], [uart, dup, dup])
    chosen = node([prop("name", b"chosen\0"),
                   prop("mac-address-wifi0", b"macaddr/wifiaddr\0", True),
                   prop("serial-number", b"syscfg/SrNm/0x20\0", True),
                   prop("unknown", b"syscfg/Mystery\0", True)])
    return node([prop("name", b"device-tree\0"), prop("compatible", b"VMA2MACOS\0x\0")], [arm_io, chosen])


class TestDeviceTree(unittest.TestCase):
    def test_round_trip_is_identical(self) -> None:
        blob = sample_dt()
        self.assertEqual(appledt.DeviceTree(blob).serialize(), blob)

    def test_paths_and_duplicate_names(self) -> None:
        dt = appledt.DeviceTree(sample_dt())
        self.assertEqual(dt.root, "/device-tree")
        self.assertEqual(dt.children["/device-tree/arm-io"],
                         ["/device-tree/arm-io/uart0", "/device-tree/arm-io/cpu", "/device-tree/arm-io/cpu#2"])
        self.assertEqual(dt.get("/device-tree/arm-io/uart0", "reg"), struct.pack("<2Q", 0x1000, 0x100))

    def test_edits_survive_serialization(self) -> None:
        dt = appledt.DeviceTree(sample_dt())
        dt.set_u32("/device-tree", "clock-frequency", 54000000)
        dt.put_u64("/device-tree/chosen", "dram-base", 0x42F04000)
        dt.set("/device-tree/arm-io/uart0", "reg", b"\1\2\3")  # unaligned value gets padded
        del dt.nodes["/device-tree/arm-io/cpu#2"]
        dt.children["/device-tree/arm-io"].remove("/device-tree/arm-io/cpu#2")
        again = appledt.DeviceTree(dt.serialize())
        self.assertEqual(again.get("/device-tree", "clock-frequency"), struct.pack("<I", 54000000))
        self.assertEqual(again.get("/device-tree/chosen", "dram-base"), struct.pack("<Q", 0x42F04000))
        self.assertEqual(again.get("/device-tree/arm-io/uart0", "reg"), b"\1\2\3")
        self.assertEqual(len(again.children["/device-tree/arm-io"]), 2)

    def test_set_on_missing_node_fails(self) -> None:
        with self.assertRaises(KeyError):
            appledt.DeviceTree(sample_dt()).set("/device-tree/nope", "x", b"")

    def test_resolve_placeholders(self) -> None:
        dt = appledt.DeviceTree(sample_dt())
        log = dt.resolve_placeholders()
        chosen = dt.nodes["/device-tree/chosen"]
        self.assertEqual(chosen["mac-address-wifi0"].value, bytes(6))
        self.assertEqual(chosen["serial-number"].value, bytes(0x20))
        self.assertNotIn("unknown", chosen)
        self.assertEqual(len(log), 3)
        self.assertFalse(any(p.placeholder for props in dt.nodes.values() for p in props.values()))

    def test_rejects_truncated(self) -> None:
        with self.assertRaises(ValueError):
            appledt.DeviceTree(sample_dt()[:-5])
        with self.assertRaises(ValueError):
            appledt.DeviceTree(b"\x01\x00")


class TestNvram(unittest.TestCase):
    spec = nvram.NVRAMBootSpec(format="chrp-v2", bank_size=0x4000, bank_count=1, common_end=0x2000)

    def test_layout_and_adler(self) -> None:
        bank = nvram.empty_bank(self.spec)
        self.assertEqual(len(bank), 0x4000)
        self.assertEqual(bank[4:16].rstrip(b"\0"), b"2nvram")
        self.assertEqual(struct.unpack_from("<H", bank, 2)[0], 2)  # 32-byte header partition
        self.assertEqual(bank[0x20 + 4 : 0x30].rstrip(b"\0"), b"2common")
        self.assertEqual(struct.unpack_from("<H", bank, 0x22)[0], (0x2000 - 0x20) // 16)
        self.assertEqual(bank[0x2000 + 4 : 0x2010].rstrip(b"\0"), b"2system")
        self.assertEqual(struct.unpack_from("<H", bank, 0x2002)[0], 0x2000 // 16)
        self.assertEqual(struct.unpack_from("<I", bank, 20)[0], 1)
        self.assertEqual(struct.unpack_from("<I", bank, 16)[0], zlib.adler32(bank[20:]))

    def test_header_checksums_verify(self) -> None:
        bank = nvram.empty_bank(self.spec)
        for off in (0, 0x20, 0x2000):
            self.assertEqual(bank[off + 1], nvram.chrp_checksum(bank[off : off + 16]))

    def test_checksum_end_around_carry(self) -> None:
        self.assertEqual(nvram.chrp_checksum(bytes([0xFF, 0, 0x02]) + bytes(13)), 0x02)

    def test_v1_names_and_bad_specs(self) -> None:
        self.assertEqual(nvram.empty_bank(nvram.NVRAMBootSpec(format="chrp-v1"))[4:9], b"nvram")
        with self.assertRaises(ValueError):
            nvram.empty_bank(nvram.NVRAMBootSpec(format="v3"))
        with self.assertRaises(ValueError):
            nvram.empty_bank(nvram.NVRAMBootSpec(common_end=0x4000))
        with self.assertRaises(ValueError):
            nvram.NVRAMBootSpec(common_end=0x2001)
        with self.assertRaises(ValueError):
            nvram.NVRAMBootSpec(bank_count=0)


if __name__ == "__main__":
    unittest.main()
