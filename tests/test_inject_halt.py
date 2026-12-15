#!/usr/bin/env python3
"""HALT_PSCI in malum-xlate/inject_el1_shim.py must match its assembly source."""
from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "malum-xlate"))

import inject_el1_shim  # noqa: E402

SOURCE = """
mov x1, x0
movz x0, #0x0008
movk x0, #0x8400, lsl #16
cbz w1, 1f
add x0, x0, #1
1: hvc #0
b .
"""


@unittest.skipUnless(shutil.which("aarch64-linux-gnu-as"), "aarch64 binutils not installed")
class TestHaltPsci(unittest.TestCase):
    def test_words_match_assembler(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            src, obj, bin_ = (Path(td) / n for n in ("h.S", "h.o", "h.bin"))
            src.write_text(SOURCE)
            subprocess.run(["aarch64-linux-gnu-as", str(src), "-o", str(obj)], check=True)
            subprocess.run(["aarch64-linux-gnu-objcopy", "-O", "binary", str(obj), str(bin_)], check=True)
            words = struct.unpack(f"<{len(inject_el1_shim.HALT_PSCI)}I", bin_.read_bytes())
        self.assertEqual(words, inject_el1_shim.HALT_PSCI)


def adrp_add(pc: int, target: int, rd: int = 0) -> tuple[int, int]:
    imm = ((target & ~0xFFF) - (pc & ~0xFFF)) >> 12
    adrp = 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | rd
    add = 0x91000000 | ((target & 0xFFF) << 10) | (rd << 5) | rd
    return adrp, add


class TestFindFunctionByStrings(unittest.TestCase):
    base = inject_el1_shim.VIRT_BASE

    def image(self, second_ref_in_other_func: bool = False) -> bytearray:
        kc = bytearray(0x10000)
        kc[0x8000:0x8000 + 13] = b"MACH Reboot\n\0"
        kc[0x9010:0x9010 + 12] = b"CPU halted\n\0"
        words = [0xD503237F, 0xD503201F, *adrp_add(self.base + 0x1008, self.base + 0x8000),
                 0xD503201F, 0xD503237F if second_ref_in_other_func else 0xD503201F,
                 *adrp_add(self.base + 0x1018, self.base + 0x9010, rd=8)]
        struct.pack_into(f"<{len(words)}I", kc, 0x1000, *words)
        return kc

    def test_finds_function(self) -> None:
        va = inject_el1_shim.find_function_by_strings(
            bytes(self.image()), (b"MACH Reboot\n\0", b"CPU halted\n\0"), text_off=0x1000, text_size=0x1000)
        self.assertEqual(va, self.base + 0x1000)

    def test_rejects_refs_in_different_functions(self) -> None:
        with self.assertRaises(RuntimeError):
            inject_el1_shim.find_function_by_strings(
                bytes(self.image(True)), (b"MACH Reboot\n\0", b"CPU halted\n\0"), text_off=0x1000, text_size=0x1000)

    def test_rejects_missing_string(self) -> None:
        with self.assertRaises(RuntimeError):
            inject_el1_shim.find_function_by_strings(bytes(0x4000), (b"MACH Reboot\n\0",), 0x1000, 0x1000)


if __name__ == "__main__":
    unittest.main()
