#!/usr/bin/env python3
"""Deterministic unit tests for malum-xlate/extract_ipsw.py (synthetic inputs only)."""
from __future__ import annotations

import ctypes
import struct
import sys
import tempfile
import unittest
import uuid
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "malum-xlate"))

import extract_ipsw as ex  # noqa: E402


def der(tag: int, body: bytes) -> bytes:
    n = len(body)
    if n < 0x80:
        return bytes([tag, n]) + body
    lb = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([tag, 0x80 | len(lb)]) + lb + body


def im4p(payload: bytes, *extra: bytes) -> bytes:
    return der(0x30, der(0x16, b"IM4P") + der(0x16, b"krnl") + der(0x16, b"test")
               + der(0x04, payload) + b"".join(extra))


def segment(name: bytes, vmaddr: int, fileoff: int, filesize: int) -> bytes:
    return struct.pack("<2I16s4Q4I", ex.LC_SEGMENT_64, 72, name, vmaddr, filesize, fileoff, filesize,
                       5, 5, 0, 0)


def macho(segs: list[bytes]) -> bytes:
    cmds = b"".join(segs)
    return struct.pack("<8I", ex.MH_MAGIC_64, ex.CPU_TYPE_ARM64, 0, 12, len(segs), len(cmds), 0, 0) + cmds


GOOD_SEGS = [
    segment(b"__TEXT", ex.VMA2_VIRT_BASE, 0, 0x4000),
    segment(b"__TEXT_EXEC", ex.VMA2_VIRT_BASE + ex.VMA2_TEXT_EXEC_OFF, ex.VMA2_TEXT_EXEC_OFF,
            ex.VMA2_TEXT_EXEC_SIZE),
]


class TestIm4p(unittest.TestCase):
    def test_raw_payload(self) -> None:
        self.assertEqual(ex.unwrap_im4p(im4p(b"\x01" * 300)), b"\x01" * 300)

    def test_rejects_non_im4p(self) -> None:
        with self.assertRaises(ValueError):
            ex.unwrap_im4p(der(0x30, der(0x16, b"IMG4") + der(0x16, b"x") + der(0x16, b"y") + der(0x04, b"z")))

    def test_rejects_encrypted_payload(self) -> None:
        with self.assertRaises(ValueError):
            ex.unwrap_im4p(im4p(b"bvx2data", der(0x04, b"kbag")))

    def test_rejects_truncated(self) -> None:
        with self.assertRaises(ValueError):
            ex.unwrap_im4p(im4p(b"payload")[:-3])

    def test_lzfse_payload(self) -> None:
        lib_path = ex.find_liblzfse()
        if not lib_path:
            self.skipTest("liblzfse not installed")
        lib = ctypes.CDLL(lib_path)
        lib.lzfse_encode_buffer.restype = ctypes.c_size_t
        lib.lzfse_encode_buffer.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p
        ]
        raw = bytes(range(256)) * 64
        buf = ctypes.create_string_buffer(len(raw) + 1024)
        n = lib.lzfse_encode_buffer(buf, len(buf), raw, len(raw), None)
        self.assertGreater(n, 0)
        comp = buf.raw[:n]
        size_info = der(0x30, der(0x02, b"\x01") + der(0x02, len(raw).to_bytes(3, "big")))
        self.assertEqual(ex.unwrap_im4p(im4p(comp, size_info)), raw)
        with self.assertRaises(ValueError):
            ex.unwrap_im4p(im4p(comp))  # LZFSE without decoded size


class TestFlatLayout(unittest.TestCase):
    def test_accepts_expected_layout(self) -> None:
        segs = ex.check_flat_layout(macho(GOOD_SEGS))
        self.assertEqual([s[0] for s in segs], ["__TEXT", "__TEXT_EXEC"])

    def test_rejects_non_flat_segment(self) -> None:
        bad = GOOD_SEGS + [segment(b"__DATA", ex.VMA2_VIRT_BASE + 0x8000000, 0x7000000, 0x4000)]
        with self.assertRaisesRegex(ValueError, "__DATA"):
            ex.check_flat_layout(macho(bad))

    def test_rejects_moved_text_exec(self) -> None:
        moved = [GOOD_SEGS[0], segment(b"__TEXT_EXEC", ex.VMA2_VIRT_BASE + 0x8000, 0x8000, 0x4000)]
        with self.assertRaisesRegex(ValueError, "__TEXT_EXEC"):
            ex.check_flat_layout(macho(moved))

    def test_rejects_wrong_arch(self) -> None:
        with self.assertRaises(ValueError):
            ex.check_flat_layout(struct.pack("<8I", ex.MH_MAGIC_64, 0x01000007, 0, 0, 0, 0, 0, 0))


def fake_apfs(size: int = 0x10000) -> bytes:
    data = bytearray(size)
    data[32:36] = b"NXSB"
    return bytes(data)


class TestGptWrap(unittest.TestCase):
    def test_layout_and_crcs(self) -> None:
        apfs = fake_apfs()
        disk = ex.wrap_gpt(apfs, uuid.UUID(int=1), uuid.UUID(int=2))
        total = len(disk) // 512
        self.assertEqual(disk[510:512], b"\x55\xaa")
        self.assertEqual(disk[450], 0xEE)
        for hdr_lba, cur, backup, entries_lba in ((1, 1, total - 1, 2), (total - 1, total - 1, 1, total - 33)):
            hdr = bytearray(disk[hdr_lba * 512 : hdr_lba * 512 + 92])
            self.assertEqual(hdr[:8], b"EFI PART")
            crc = struct.unpack_from("<I", hdr, 16)[0]
            struct.pack_into("<I", hdr, 16, 0)
            self.assertEqual(crc, zlib.crc32(hdr))
            fields = struct.unpack_from("<QQQQ16sQIII", hdr, 24)
            self.assertEqual(fields[:4], (cur, backup, 34, total - 34))
            self.assertEqual(fields[5], entries_lba)
            entries = disk[entries_lba * 512 : (entries_lba + 32) * 512]
            self.assertEqual(fields[8], zlib.crc32(entries))
            ptype, _, first, last = struct.unpack_from("<16s16sQQ", entries, 0)
            self.assertEqual(ptype, ex.APFS_PART_TYPE.bytes_le)
            self.assertEqual((first, last), (40, 40 + len(apfs) // 512 - 1))
        self.assertEqual(disk[40 * 512 : 40 * 512 + len(apfs)], apfs)

    def test_ramdisk_image_inputs(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            apfs = fake_apfs()
            self.assertTrue(ex.is_gpt_disk(ex.ramdisk_disk_image(apfs, Path(td))))
            gpt = ex.wrap_gpt(apfs)
            self.assertEqual(ex.ramdisk_disk_image(gpt, Path(td)), gpt)
            with self.assertRaises(ValueError):
                ex.ramdisk_disk_image(bytes(4096), Path(td))


class TestManifest(unittest.TestCase):
    def identity(self, dev: str, variant: str, kc: str) -> dict:
        return {"Info": {"DeviceClass": dev, "Variant": variant},
                "Manifest": {"KernelCache": {"Info": {"Path": kc}}}}

    def test_prefers_erase_vma2_identity(self) -> None:
        bm = {"BuildIdentities": [
            self.identity("j274ap", "macOS Customer Erase Install", "kc.mac13g"),
            self.identity("vma2macosap", "macOS Customer Upgrade Install", "kc.upgrade"),
            self.identity("vma2macosap", "macOS Customer Erase Install", "kc.vma2"),
        ]}
        self.assertEqual(ex.manifest_path(ex.vma2_manifest(bm), "KernelCache"), "kc.vma2")

    def test_missing_vma2_identity(self) -> None:
        with self.assertRaises(ValueError):
            ex.vma2_manifest({"BuildIdentities": [self.identity("j274ap", "Erase", "kc")]})


if __name__ == "__main__":
    unittest.main()
