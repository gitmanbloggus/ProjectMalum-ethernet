#!/usr/bin/env python3
"""Tests for malum-xlate/gpt.py against a GPT image built here from the UEFI layout."""
from __future__ import annotations

import io
import struct
import sys
import unittest
import uuid
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "malum-xlate"))

import gpt  # noqa: E402

DISK_SECTORS = 32768  # 16 MiB
ENTRIES = 128
APFS = "7C3457EF-0000-11AA-AA11-00306543ECAC"
ISC = "69646961-6700-11AA-AA11-00306543ECAC"


def header(cur: int, backup: int, entries_lba: int, entries_crc: int) -> bytes:
    fields = [b"EFI PART", 0x10000, 92, 0, 0, cur, backup, 34, DISK_SECTORS - 34,
              uuid.UUID(int=1).bytes_le, entries_lba, ENTRIES, 128, entries_crc]
    fields[3] = zlib.crc32(struct.pack("<8sIIIIQQQQ16sQIII", *fields))
    return struct.pack("<8sIIIIQQQQ16sQIII", *fields).ljust(512, b"\0")


def disk(parts: list[tuple[str, int, int]]) -> io.BytesIO:
    table = bytearray(ENTRIES * 128)
    for i, (type_guid, first, last) in enumerate(parts):
        struct.pack_into("<16s16sQQQ72s", table, i * 128, uuid.UUID(type_guid).bytes_le,
                         uuid.UUID(int=i + 2).bytes_le, first, last, 0, bytes(72))
    crc = zlib.crc32(table)
    img = bytearray(DISK_SECTORS * 512)
    img[512:1024] = header(1, DISK_SECTORS - 1, 2, crc)
    img[1024:1024 + len(table)] = table
    backup_entries = DISK_SECTORS - 33
    img[backup_entries * 512 : backup_entries * 512 + len(table)] = table
    img[(DISK_SECTORS - 1) * 512 :] = header(DISK_SECTORS - 1, 1, backup_entries, crc)
    return io.BytesIO(img)


def parse(img: io.BytesIO, lba: int) -> tuple[tuple, list[tuple]]:
    raw = img.getvalue()
    h = struct.unpack_from("<8sIIIIQQQQ16sQIII", raw, lba * 512)
    check = bytearray(raw[lba * 512 : lba * 512 + 92])
    check[16:20] = bytes(4)
    assert zlib.crc32(check) == h[3], "header CRC"
    table = raw[h[10] * 512 : h[10] * 512 + ENTRIES * 128]
    assert zlib.crc32(table) == h[13], "entries CRC"
    return h, [struct.unpack_from("<16s16sQQQ72s", table, i * 128) for i in range(ENTRIES)]


class TestAddPartition(unittest.TestCase):
    def test_appends_aligned_partition_to_both_tables(self) -> None:
        img = disk([(APFS, 2048, 8191)])
        first, last = gpt.add_partition(img, 4 << 20, ISC, "iSC", unique_guid=uuid.UUID(int=99))
        self.assertEqual(first % 2048, 0)
        self.assertEqual(last - first + 1, (4 << 20) // 512)
        self.assertLessEqual(last, DISK_SECTORS - 34)
        prim_h, prim = parse(img, 1)
        back_h, back = parse(img, DISK_SECTORS - 1)
        self.assertEqual(prim, back)
        self.assertEqual((prim_h[5], prim_h[6]), (1, DISK_SECTORS - 1))
        self.assertEqual((back_h[5], back_h[6]), (DISK_SECTORS - 1, 1))
        new = prim[1]
        self.assertEqual(uuid.UUID(bytes_le=new[0]), uuid.UUID(ISC))
        self.assertEqual(uuid.UUID(bytes_le=new[1]), uuid.UUID(int=99))
        self.assertEqual((new[2], new[3]), (first, last))
        self.assertEqual(new[5].decode("utf-16-le").rstrip("\0"), "iSC")
        self.assertEqual(prim[0][2:4], (2048, 8191))

    def test_rejects_overlap(self) -> None:
        img = disk([(APFS, 2048, DISK_SECTORS - 2048)])
        with self.assertRaises(ValueError):
            gpt.add_partition(img, 4 << 20, ISC, "iSC")

    def test_rejects_corrupt_header(self) -> None:
        img = disk([(APFS, 2048, 8191)])
        img.getbuffer()[512 + 40] ^= 1
        with self.assertRaises(ValueError):
            gpt.add_partition(img, 4 << 20, ISC, "iSC")

    def test_rejects_corrupt_entries(self) -> None:
        img = disk([(APFS, 2048, 8191)])
        img.getbuffer()[1024 + 40] ^= 1
        with self.assertRaises(ValueError):
            gpt.add_partition(img, 4 << 20, ISC, "iSC")

    def test_rejects_full_table(self) -> None:
        img = disk([(APFS, 40 + i, 40 + i) for i in range(ENTRIES)])
        with self.assertRaises(ValueError):
            gpt.add_partition(img, 4 << 20, ISC, "iSC")


if __name__ == "__main__":
    unittest.main()
