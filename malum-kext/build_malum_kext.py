#!/usr/bin/env python3
"""Build and inject the clean-room C++20 Raspberry Pi 5 (BCM2712) hardware driver
suite (`pi5_kext`) into macOS 27.2.1 `vma2_arm64_e.img`.

Memory placement inside dead FairPlayIOKit cipher regions (zero live symbol overlap):
  - RX (.text + .rodata): 0xfffffe0008d88000 .. 0xfffffe0008df7000 (444 KiB max)
  - RW (.data + .bss)   : 0xfffffe000ad1e000 .. 0xfffffe000ad24000 ( 24 KiB max)

Single-instruction hook in bsd_init:
  - 0xfffffe000a474e8c: `bl _IOFindBSDRoot` -> `bl ravyn_pi5_before_find_bsd_root`
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import struct
import subprocess
from pathlib import Path

VIRT_BASE = 0xfffffe0007004000
KEXT_RX_VA = 0xfffffe0008d88000
KEXT_RX_MAX = 0x6f000
KEXT_RW_VA = 0xfffffe000ad1e000
KEXT_RW_MAX = 0x6000
HOOK_BL_VA = 0xfffffe000a474e8c
HOOK_EXPECTED_INSN = 0x940d1847  # bl 0xfffffe000a7bafa8 (_IOFindBSDRoot)

SOURCES = [
    "vc_mailbox.cpp",
    "status_bcm2712.cpp",
    "led_bcm2712.cpp",
    "rtc_bcm2712.cpp",
    "sdhci_bcm2712.cpp",
    "pcie_bcm2712.cpp",
    "nvme_bcm2712.cpp",
    "v3d71_hw.cpp",
    "malum_v3d_service.cpp",
    "display_bcm2712.cpp",
    "iomfb_pi5.cpp",
    "eth_rp1_macb.cpp",
    "usb_storage_rp1.cpp",
    "xhci_rp1.cpp",
    "sdio_bcm2712.cpp",
    "wifi_bcm43455.cpp",
    "pwrbtn_bcm2712.cpp",
    "apple_usb.cpp",
    "malum_pi5_entry.cpp",
]


def enc_bl(pc: int, target: int) -> int:
    delta = (target - pc) >> 2
    if not (-(1 << 25) <= delta < (1 << 25)):
        raise ValueError(f"BL target out of range: {pc:#x} -> {target:#x}")
    return 0x94000000 | (delta & 0x3ffffff)


def main() -> None:
    here = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser()
    ap.add_argument("--kc-ref", type=Path,
                    default=Path(os.environ.get("MALUM_KC_REF", "build/work/vma2_arm64.img")))
    ap.add_argument("--kc-in", type=Path,
                    default=Path(os.environ.get("MALUM_KC_IN", "build/work/vma2_arm64_e.img")))
    ap.add_argument("--kc-out", type=Path,
                    default=Path(os.environ.get("MALUM_KC_IN", "build/work/vma2_arm64_e.img")))
    ap.add_argument("--build-dir", type=Path,
                    default=Path(os.environ.get("MALUM_BUILD_DIR", "build/malum-kext")))
    ap.add_argument("--compile-only", action="store_true",
                    help="Compile and link ELF without modifying kernelcache")
    ap.add_argument("--synthetic-kpi", action="store_true",
                    help="Use synthetic KPI stubs for CI/host -Werror compile checks without Apple kernelcache")
    ap.add_argument("--apple-usb", action="store_true",
                    help="Hand the RP1 xHCI controllers to Apple's USB stack (docs/APPLE-USB-STACK.md); "
                         "the boot image also needs apple_usb_dt.py")
    args = ap.parse_args()

    if args.synthetic_kpi and not args.compile_only:
        raise SystemExit(
            'ERROR: --synthetic-kpi is restricted to --compile-only verification '
            'and cannot patch or emit deployable hardware images.'
        )

    missing_tools = [t for t in ('clang++', 'ld.lld', 'llvm-objcopy', 'llvm-nm') if shutil.which(t) is None]
    if missing_tools:
        raise SystemExit(
            f'ERROR: missing required toolchain binaries in PATH: {", ".join(missing_tools)}'
        )

    build = args.build_dir
    build.mkdir(parents=True, exist_ok=True)

    # 1. Auto-generate KPI linker script and vtable slot header
    kpi_cmd = ["python3", str(here / "gen_vma2_kpi.py"), "--out-dir", str(build)]
    kpi_cmd += ["--synthetic"] if args.synthetic_kpi else ["--kc", str(args.kc_ref)]
    subprocess.run(kpi_cmd, check=True)

    # 2. Compile every C++20 translation unit with strict zero-warning flags
    objs: list[Path] = []
    cflags = [
        "clang++",
        "--target=aarch64-none-elf",
        "-std=c++20",
        "-ffreestanding",
        "-nostdlib",
        "-O2",
        "-mcpu=cortex-a76",
        "-mgeneral-regs-only",
        # DMA rings and buffers are ml_io_map()ped as Device memory, where misaligned accesses fault;
        # without this, clang merges byte loads (e.g. read_le16 at an odd offset) into ldurh.
        "-mstrict-align",
        "-fno-pic",
        "-fno-pie",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-stack-protector",
        "-fno-threadsafe-statics",
        "-fno-use-cxa-atexit",
        "-fno-builtin",
        "-Wall",
        "-Wextra",
        "-Werror",
        f"-I{here}",
        f"-I{build}",
    ]
    for src_name in SOURCES:
        obj = build / (Path(src_name).stem + ".o")
        subprocess.run([*cflags, "-c", str(here / src_name), "-o", str(obj)], check=True)
        objs.append(obj)

    # 3. Link into exact RX (FairPlayIOKit __TEXT_EXEC) and RW (FairPlayIOKit __DATA) addresses
    ld_path = build / "pi5_kext.ld"
    ld_path.write_text(f"""
INCLUDE "{build / 'vma2_kpi_addrs.ld'}"
ENTRY(ravyn_pi5_before_find_bsd_root)
SECTIONS {{
  . = {KEXT_RX_VA:#x};
  .text : ALIGN(16) {{
    *(.text.startup*)
    KEEP(*(.text.malum_hooks))
    *(.text*)
  }}
  .rodata : ALIGN(16) {{
    KEEP(*(.rodata.malum_msi_frame))
    *(.rodata*)
  }}
  _rx_end = .;

  . = {KEXT_RW_VA:#x};
  .data : ALIGN(16) {{
    *(.data*)
  }}
  .bss : ALIGN(16) {{
    *(.bss*)
    *(COMMON)
  }}
  _rw_end = .;

  /DISCARD/ : {{ *(.comment) *(.note*) *(.eh_frame*) *(.ARM*) }}
}}
""")

    elf_name = "pi5_kext_SYNTHETIC_DO_NOT_DEPLOY.elf" if args.synthetic_kpi else "pi5_kext.elf"
    elf_path = build / elf_name
    subprocess.run(
        ["ld.lld", "-T", str(ld_path), "--gc-sections", "-z", "max-page-size=16384",
         *[str(o) for o in objs], "-o", str(elf_path)],
        check=True,
    )

    # 4. Extract RX and RW payloads and verify symbol & size invariants
    rx_bin = build / ("pi5_kext_rx.synthetic.tmp" if args.synthetic_kpi else "pi5_kext_rx.bin")
    rw_bin = build / ("pi5_kext_rw.synthetic.tmp" if args.synthetic_kpi else "pi5_kext_rw.bin")
    subprocess.run(
        ["llvm-objcopy", "-O", "binary", "-j", ".text", "-j", ".rodata", str(elf_path), str(rx_bin)],
        check=True,
    )
    subprocess.run(
        ["llvm-objcopy", "-O", "binary", "-j", ".data", str(elf_path), str(rw_bin)],
        check=True,
    )

    nm_out = subprocess.check_output(["llvm-nm", str(elf_path)], text=True)
    syms: dict[str, int] = {}
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            try:
                syms[parts[2]] = int(parts[0], 16)
            except ValueError:
                pass

    rx_bytes = rx_bin.read_bytes()
    rw_bytes = rw_bin.read_bytes()
    if args.synthetic_kpi:
        rx_bin.unlink(missing_ok=True)
        rw_bin.unlink(missing_ok=True)
    rx_span = syms["_rx_end"] - KEXT_RX_VA
    rw_span = syms["_rw_end"] - KEXT_RW_VA
    entry_va = syms["ravyn_pi5_before_find_bsd_root"]

    assert 0 < len(rx_bytes) <= KEXT_RX_MAX and rx_span <= KEXT_RX_MAX, (
        f"RX overflow: {rx_span:#x} > {KEXT_RX_MAX:#x}"
    )
    assert rw_span <= KEXT_RW_MAX, f"RW overflow: {rw_span:#x} > {KEXT_RW_MAX:#x}"

    print(
        f"[PI5-KEXT] Built clean C++20 suite: RX={len(rx_bytes)}B @ {KEXT_RX_VA:#x} | "
        f"RW(data+bss)={rw_span}B ({len(rw_bytes)}B init) @ {KEXT_RW_VA:#x} | "
        f"entry={entry_va:#x}"
    )
    if args.compile_only:
        return

    # 5. Inject RX payload, zero+write RW payload, and patch bsd_init BL -> entry
    kc = bytearray(args.kc_in.read_bytes())

    rx_off = KEXT_RX_VA - VIRT_BASE
    kc[rx_off : rx_off + len(rx_bytes)] = rx_bytes

    rw_off = KEXT_RW_VA - VIRT_BASE
    kc[rw_off : rw_off + rw_span] = b"\x00" * rw_span
    if rw_bytes:
        kc[rw_off : rw_off + len(rw_bytes)] = rw_bytes

    hook_off = HOOK_BL_VA - VIRT_BASE
    cur_insn = struct.unpack_from("<I", kc, hook_off)[0]
    new_insn = enc_bl(HOOK_BL_VA, entry_va)
    cur_is_kext_bl = False
    if (cur_insn & 0xfc000000) == 0x94000000:
        imm26 = cur_insn & 0x3ffffff
        if imm26 & (1 << 25):
            imm26 -= (1 << 26)
        cur_target = HOOK_BL_VA + (imm26 << 2)
        cur_is_kext_bl = (KEXT_RX_VA <= cur_target < KEXT_RX_VA + KEXT_RX_MAX)
    if cur_insn not in (HOOK_EXPECTED_INSN, new_insn) and not cur_is_kext_bl:
        raise RuntimeError(f"Unexpected instruction at {HOOK_BL_VA:#x}: {cur_insn:#010x}")
    struct.pack_into("<I", kc, hook_off, new_insn)

    if args.apple_usb:
        import apple_usb_patches
        import gen_vma2_kpi

        ref = args.kc_ref.read_bytes()
        kc_syms, _ = gen_vma2_kpi.load_symbols(args.kc_ref)
        set_spec = gen_vma2_kpi.find_iodmacommand_set_specification(ref, kc_syms)
        for line in apple_usb_patches.apply(kc, ref, kc_syms, set_spec, syms,
                                            KEXT_RX_VA, KEXT_RX_VA + KEXT_RX_MAX):
            print(f"[PI5-KEXT] apple-usb {line}")
        layout = {"msi_frame_va": hex(syms["ravyn_apple_usb_msi_frame"])}
        (build / "apple_usb.json").write_text(json.dumps(layout, indent=2) + "\n")
        print(f"[PI5-KEXT] apple-usb MSI frame @ {layout['msi_frame_va']} -> {build / 'apple_usb.json'}")

    args.kc_out.write_bytes(kc)
    print(f"[PI5-KEXT] Injected into {args.kc_out} | hook {HOOK_BL_VA:#x} -> {entry_va:#x}")


if __name__ == "__main__":
    main()
