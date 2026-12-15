"""Append a partition to a GPT disk image in place, updating both tables and their CRCs (512-byte sectors)."""
from __future__ import annotations

import struct
import uuid
import zlib
from typing import BinaryIO

SECTOR = 512
HEADER = struct.Struct("<8sIIIIQQQQ16sQIII")  # UEFI 2.10 table 5-5, 92 bytes
ENTRY = struct.Struct("<16s16sQQQ72s")  # UEFI 2.10 table 5-6, 128 bytes


def _read_header(f: BinaryIO, lba: int) -> list:
    f.seek(lba * SECTOR)
    raw = f.read(SECTOR)
    hdr = list(HEADER.unpack_from(raw))
    if hdr[0] != b"EFI PART" or hdr[2] != HEADER.size or hdr[12] != ENTRY.size:
        raise ValueError(f"no GPT header at LBA {lba}")
    if zlib.crc32(raw[:16] + bytes(4) + raw[20 : HEADER.size]) != hdr[3]:
        raise ValueError(f"GPT header CRC mismatch at LBA {lba}")
    return hdr


def _write_header(f: BinaryIO, hdr: list, entries_crc: int) -> None:
    hdr[13] = entries_crc
    hdr[3] = 0
    hdr[3] = zlib.crc32(HEADER.pack(*hdr))
    f.seek(hdr[5] * SECTOR)
    f.write(HEADER.pack(*hdr))


def add_partition(f: BinaryIO, size_bytes: int, type_guid: str, name: str,
                  align_bytes: int = 1 << 20, unique_guid: uuid.UUID | None = None) -> tuple[int, int]:
    """Add a partition that ends at the last usable LBA; returns its (first, last) LBA."""
    primary = _read_header(f, 1)
    backup = _read_header(f, primary[6])
    count = primary[11]
    f.seek(primary[10] * SECTOR)
    table = bytearray(f.read(count * ENTRY.size))
    if zlib.crc32(table) != primary[13] or backup[13] != primary[13]:
        raise ValueError("GPT partition entry CRC mismatch")

    entries = [list(ENTRY.unpack_from(table, i * ENTRY.size)) for i in range(count)]
    used = [e for e in entries if any(e[0])]
    free = next((i for i, e in enumerate(entries) if not any(e[0])), None)
    if free is None:
        raise ValueError("no free GPT entry")

    align = align_bytes // SECTOR
    first = (primary[8] + 1 - size_bytes // SECTOR) // align * align
    last = first + size_bytes // SECTOR - 1
    if size_bytes % SECTOR or first < primary[7] or any(e[3] >= first for e in used):
        raise ValueError(f"no room for {size_bytes} B at the end of the disk")

    guid = unique_guid or uuid.uuid4()
    ENTRY.pack_into(table, free * ENTRY.size, uuid.UUID(type_guid).bytes_le, guid.bytes_le,
                    first, last, 0, name.encode("utf-16-le").ljust(72, b"\0"))
    crc = zlib.crc32(table)
    for hdr in (primary, backup):
        f.seek(hdr[10] * SECTOR)
        f.write(table)
        _write_header(f, hdr, crc)
    return first, last
