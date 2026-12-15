#!/usr/bin/env python3
"""Build empty Apple CHRP NVRAM banks for /chosen/nvram-proxy-data (XNU IONVRAMCHRPHandler).

Bank layout: 32-byte header partition ("nvram"/"2nvram": CHRP header, u32 adler32, u32 generation,
8 bytes padding), then the "common" partition up to common_end, then "system" to the end of the bank.
Partition lengths are little-endian u16 counts of 16-byte blocks. XNU panics if the adler32
(over the bank from the generation field onward) does not match.
"""
from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass

BLOCK = 16
HEADER_SIZE = 32
SIG_HEADER = 0x5A
SIG_PARTITION = 0x70
PREFIX = {"chrp-v1": "", "chrp-v2": "2"}


@dataclass(frozen=True)
class NVRAMBootSpec:
    format: str = "chrp-v2"
    bank_size: int = 0x4000
    bank_count: int = 1
    common_end: int = 0x2000

    def __post_init__(self) -> None:
        if self.format not in PREFIX:
            raise ValueError(f"unsupported NVRAM format {self.format!r}")
        if self.bank_size <= 0 or self.bank_size % BLOCK:
            raise ValueError(f"bank_size must be a positive multiple of {BLOCK}: {self.bank_size}")
        if self.bank_count < 1:
            raise ValueError(f"bank_count must be >= 1: {self.bank_count}")
        if self.common_end % BLOCK or not (HEADER_SIZE + BLOCK <= self.common_end <= self.bank_size - BLOCK):
            raise ValueError(
                f"common_end must be a multiple of {BLOCK} within "
                f"[{HEADER_SIZE + BLOCK:#x}, {self.bank_size - BLOCK:#x}]: {self.common_end:#x}"
            )


def chrp_checksum(header: bytes) -> int:
    """8-bit end-around-carry sum of the 16-byte header, skipping the checksum byte."""
    csum = 0
    for b in header[:1] + header[2:16]:
        csum += b
        if csum > 0xFF:
            csum = (csum & 0xFF) + 1
    return csum


def chrp_header(sig: int, name: str, size: int) -> bytes:
    if size % BLOCK or not BLOCK <= size <= 0xFFFF * BLOCK:
        raise ValueError(f"partition {name!r} size {size:#x} is not a valid block count")
    raw = name.encode("ascii")
    if len(raw) > 12:
        raise ValueError(f"partition name {name!r} longer than 12 bytes")
    hdr = bytearray(struct.pack("<BBH12s", sig, 0, size // BLOCK, raw))
    hdr[1] = chrp_checksum(hdr)
    return bytes(hdr)


def empty_bank(spec: NVRAMBootSpec, generation: int = 1) -> bytes:
    """One bank with empty common and system partitions."""
    if spec.format not in PREFIX:
        raise ValueError(f"unsupported NVRAM format {spec.format!r}")
    if not HEADER_SIZE + BLOCK <= spec.common_end <= spec.bank_size - BLOCK:
        raise ValueError(f"common_end {spec.common_end:#x} outside bank of {spec.bank_size:#x}")
    p = PREFIX[spec.format]
    bank = bytearray(spec.bank_size)
    bank[0:16] = chrp_header(SIG_HEADER, f"{p}nvram", HEADER_SIZE)
    bank[HEADER_SIZE : HEADER_SIZE + 16] = chrp_header(SIG_PARTITION, f"{p}common", spec.common_end - HEADER_SIZE)
    bank[spec.common_end : spec.common_end + 16] = chrp_header(
        SIG_PARTITION, f"{p}system", spec.bank_size - spec.common_end)
    struct.pack_into("<I", bank, 20, generation)
    struct.pack_into("<I", bank, 16, zlib.adler32(bytes(bank[20:])))
    return bytes(bank) * spec.bank_count
