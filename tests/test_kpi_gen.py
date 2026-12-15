#!/usr/bin/env python3
"""Unit tests for malum-kext/gen_vma2_kpi.py and synthetic-KPI safety guards."""
from __future__ import annotations

import re
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "malum-kext"))

import gen_vma2_kpi  # noqa: E402


def _chained_kernelcache(slot_raws: list[int]) -> bytes:
    """Minimal Mach-O with one format-8 (64 kernel cache) chained segment."""
    buf = bytearray(0x3000)
    seg_cmd = struct.pack(
        "<II16sQQQQIIII",
        0x19, 72, b"__DATA_CONST",
        gen_vma2_kpi.VIRT_BASE, 0x100000, 0, 0x3000,
        3, 3, 0, 0,
    )
    fix_cmd = struct.pack("<IIII", 0x80000034, 16, 0x800, 60)
    struct.pack_into("<8I", buf, 0, 0xFEEDFACF, 0x0100000C, 0, 12, 2, len(seg_cmd) + len(fix_cmd), 0, 0)
    buf[32:32 + len(seg_cmd)] = seg_cmd
    buf[32 + len(seg_cmd):32 + len(seg_cmd) + len(fix_cmd)] = fix_cmd
    struct.pack_into("<7I", buf, 0x800, 0, 28, 0, 0, 0, 1, 0)
    struct.pack_into("<II", buf, 0x800 + 28, 1, 8)
    struct.pack_into("<IHHQIH", buf, 0x800 + 28 + 8, 24, 0x4000, 8, 0, 0, 1)
    struct.pack_into("<H", buf, 0x800 + 28 + 8 + 22, 0xFFFF)
    for i, raw in enumerate(slot_raws):
        struct.pack_into("<Q", buf, 0x1000 + 16 + i * 8, raw)
    return bytes(buf)


def _kernel_cache_ptr(target_off: int, cache_level: int = 0) -> int:
    # dyld_chained_ptr_64_kernel_cache_rebase: target:30, cacheLevel:2,
    # diversity:16, addrDiv:1, key:2, next:12, isAuth:1
    return target_off | (cache_level << 30) | (0x3771 << 32) | (1 << 48) | (1 << 63)


class TestGenVma2Kpi(unittest.TestCase):
    def test_vtable_slots_decodes_kernel_cache_chained_pointers(self) -> None:
        targets = [0x12340, 0x20000, 0x23450, 0x30000, 0x31000, 0x32000]
        raws = [_kernel_cache_ptr(t) for t in targets] + [0]
        raw = _chained_kernelcache(raws)
        slots = gen_vma2_kpi.vtable_slots(raw, gen_vma2_kpi.VIRT_BASE + 0x1000)
        self.assertEqual(slots, [gen_vma2_kpi.VIRT_BASE + t for t in targets])

    def test_vtable_slots_rejects_nonzero_cache_level(self) -> None:
        raws = [_kernel_cache_ptr(0x12340, cache_level=1)] + [_kernel_cache_ptr(0x20000)] * 6
        raw = _chained_kernelcache(raws)
        with self.assertRaises(RuntimeError):
            gen_vma2_kpi.vtable_slots(raw, gen_vma2_kpi.VIRT_BASE + 0x1000)

    def test_synthetic_mode_emits_all_required_kpis_and_slots(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "malum-kext" / "gen_vma2_kpi.py"),
                    "--synthetic",
                    "--out-dir",
                    str(out_dir),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)

            ld_path = out_dir / "vma2_kpi_addrs.ld"
            hpp_path = out_dir / "vma2_kpi_slots.hpp"
            self.assertTrue(ld_path.is_file())
            self.assertTrue(hpp_path.is_file())

            ld_text = ld_path.read_text()
            self.assertIn("MALUM_SYNTHETIC_KPI_DO_NOT_DEPLOY", ld_text)
            for alias, _sym in gen_vma2_kpi.REQUIRED_KPIS:
                pattern = rf"PROVIDE\({re.escape(alias)}\s*=\s*0x[0-9a-fA-F]+\);"
                self.assertRegex(ld_text, pattern, f"Missing synthetic KPI symbol {alias}")

            hpp_text = hpp_path.read_text()
            self.assertIn("inline constexpr bool kMalumSyntheticKpiBuild = true;", hpp_text)
            for slot_name in (
                "kSlotMetaClassAlloc",
                "kSlotStart",
                "kSlotUCExternalMethod",
                "kSlotBlkDoAsyncReadWrite",
                "kSlotEthGetIfnet",
                "kSlotMfbDisplayWidth",
                "kSlotHidNewReportDescriptor",
            ):
                self.assertIn(f"inline constexpr uint32_t {slot_name} =", hpp_text)

    def test_missing_kernelcache_fails_cleanly(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "malum-kext" / "gen_vma2_kpi.py"),
                    "--kc",
                    str(out_dir / "does_not_exist.img"),
                    "--out-dir",
                    str(out_dir),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0)

    def test_build_malum_kext_rejects_deployable_synthetic_build(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "malum-kext" / "build_malum_kext.py"),
                    "--synthetic-kpi",
                    "--build-dir",
                    td,
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("--compile-only", proc.stderr)


def chained_image(fmt: int, vtable: list[int]) -> bytes:
    """Mach-O header + LC_DYLD_CHAINED_FIXUPS (one segment) + vtable at offset 0x200."""
    fixups_off = 0x100
    lc = struct.pack("<4I", gen_vma2_kpi.LC_DYLD_CHAINED_FIXUPS, 16, fixups_off, 0x40)
    header = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 12, 1, len(lc), 0, 0) + lc
    fixups = struct.pack("<7I", 0, 0x20, 0, 0, 0, 1, 0).ljust(0x20, b"\0")
    fixups += struct.pack("<2I", 1, 8) + struct.pack("<IHHQQH", 22, 0x4000, fmt, 0, 0, 0)
    img = bytearray(0x200)
    img[: len(header)] = header
    img[fixups_off : fixups_off + len(fixups)] = fixups
    return bytes(img) + struct.pack("<2Q", 0, 0) + struct.pack(f"<{len(vtable)}Q", *vtable) + bytes(16)


class TestChainedVtables(unittest.TestCase):
    targets = [gen_vma2_kpi.VIRT_BASE + 0x1000 * (i + 1) for i in range(8)]

    def test_kernel_cache_format(self) -> None:
        raw = [(1 << 63) | (0x5 << 51) | (t - gen_vma2_kpi.VIRT_BASE) for t in self.targets]
        img = chained_image(gen_vma2_kpi.DYLD_CHAINED_PTR_64_KERNEL_CACHE, raw)
        self.assertEqual(gen_vma2_kpi.vtable_slots(img, gen_vma2_kpi.VIRT_BASE + 0x200), self.targets)

    def test_arm64e_kernel_format(self) -> None:
        raw = [((1 << 63) if i % 2 else 0) | (t - gen_vma2_kpi.VIRT_BASE) for i, t in enumerate(self.targets)]
        img = chained_image(gen_vma2_kpi.DYLD_CHAINED_PTR_ARM64E_KERNEL, raw)
        self.assertEqual(gen_vma2_kpi.vtable_slots(img, gen_vma2_kpi.VIRT_BASE + 0x200), self.targets)

    def test_unsupported_format_rejected(self) -> None:
        with self.assertRaises(RuntimeError):
            gen_vma2_kpi.chained_pointer_format(chained_image(2, self.targets))


if __name__ == "__main__":
    unittest.main()
