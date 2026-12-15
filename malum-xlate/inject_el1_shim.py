#!/usr/bin/env python3
"""Compile the pure-EL1 shim (malum_el1_shim.c: EL0 arm64e emulation + GICv2/GICv3 helpers) and
inject it into a macOS 27.2.1 (26B131) vma2 kernelcache inside FairPlayIOKit's unused RX body
at 0xfffffe0008d80000.

Fresh mode (default) patches a translated but not yet injected kernelcache: it checks every
original instruction, installs the shim, its hooks and the one-time boot patches.

--reinject replaces the shim in a kernelcache that already carries an injected shim (for example
one extracted from a booted kernel_2712 image). It checks that every hook site still branches into
the shim region, relocates the shim and its trampolines, and leaves the one-time patches alone.
Output is written atomically; the input is never modified in place unless --kc-out equals --kc-in.
"""
from __future__ import annotations

import argparse
import os
import struct
import subprocess
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parent

VIRT_BASE = 0xFFFFFE0007004000
SHIM_VA = 0xFFFFFE0008D80000
SHIM_REGION = 0x8000  # 32 KiB inside FairPlayIOKit dead cipher body; pi5 kext RX starts right after
HOOK_VA = 0xFFFFFE000A0A450C  # sleh_synchronous, ESR_EC == 0 callout (10 instruction slots)
HOOK_SLOTS = 10
RET_OK_VA = 0xFFFFFE000A0A4C7C
FALL_VA = 0xFFFFFE000A0A4534
TRAMP_STRIDE = 32
TRAMP_COUNT = 4  # pe_fiq_init, sleh_fiq IAR0, sleh_fiq EOIR0, sleh_irq

# arm_saved_state64 offsets (flavor/count header + x[29], fp, lr, sp, pc, cpsr, aspsr, far, esr)
SS_FAR_OFF = 0x118
SS_ESR_OFF = 0x120

# Hook sites: (site VA, original instruction, kind)
PE_VA, PE_ORIG = 0xFFFFFE000A7F7B24, 0xD53800A8  # pe_fiq_init: mrs x8, mpidr_el1
IAR_VA, IAR_ORIG = 0xFFFFFE000A0A81B0, 0xD538C814  # sleh_fiq: mrs x20, icc_iar0_el1
EOIR_VA, EOIR_ORIG = 0xFFFFFE000A0A81D0, 0xD518C834  # sleh_fiq: msr icc_eoir0_el1, x20
IRQ_VA, IRQ_ORIG = 0xFFFFFE000A0A7E38, 0xD0005EA8  # sleh_irq
INIT_DIST_VA = 0xFFFFFE0007FB06CC  # AppleARMGICv2::initSharedInterface + 4
INIT_CPU_VA = 0xFFFFFE0007FB0730  # AppleARMGICv2::initBankedInterface + 4

# AppleVPKeyStore::_hw_crypt: replaced with a clean-room corecrypto AES-256-CBC body so
# keystore users (powerd, loginwindow) do not block forever on the absent IOAESAccelerator.
VA_HW_CRYPT = 0xFFFFFE00089A88E0
SZ_HW_CRYPT = 0x1E0
VA_AES_ENC_KEY256 = 0xFFFFFE000A6B6C30
VA_AES_DEC_KEY256 = 0xFFFFFE000A6B6CC4
VA_AES_ENC_CBC = 0xFFFFFE000A6B6850
VA_AES_DEC_CBC = 0xFFFFFE000A6B69F0

ASM_HW_CRYPT = r"""
.text
.global _hw_crypt
_hw_crypt:
    bti     c
    pacibsp
    tst     w4, #0xf
    b.eq    1f
    mov     w0, #0
    ret
1:
    cbnz    w4, 2f
    mov     w0, #1
    ret
2:
    sub     sp, sp, #0x180
    stp     x21, x22, [sp, #0x150]
    stp     x19, x20, [sp, #0x160]
    stp     x29, x30, [sp, #0x170]
    add     x29, sp, #0x170

    mov     w19, w0
    cmp     w19, #0
    csel    x20, x2, x3, ne
    csel    x21, x3, x2, ne
    lsr     w22, w4, #4

    stp     xzr, xzr, [sp, #0x140]
    cbz     x1, 3f
    ldp     x8, x9, [x1]
    stp     x8, x9, [sp, #0x140]
3:
    adr     x0, uid_key
    mov     x1, sp
    cbz     w19, do_decrypt

do_encrypt:
.global bl_enc_key
bl_enc_key:
    nop
    mov     x0, x20
    add     x1, sp, #0x140
    mov     w2, w22
    mov     x3, x21
    mov     x4, sp
.global bl_enc_cbc
bl_enc_cbc:
    nop
    b       done

do_decrypt:
.global bl_dec_key
bl_dec_key:
    nop
    mov     x0, x20
    add     x1, sp, #0x140
    mov     w2, w22
    mov     x3, x21
    mov     x4, sp
.global bl_dec_cbc
bl_dec_cbc:
    nop

done:
    cmp     w0, #0
    cset    w0, eq

    ldp     x29, x30, [sp, #0x170]
    ldp     x19, x20, [sp, #0x160]
    ldp     x21, x22, [sp, #0x150]
    add     sp, sp, #0x180
    ret

    .balign 16
uid_key:
    .ascii  "RavynOS-Pi5-BCM2712-AKS-UID-Key!"
"""


def off(va: int) -> int:
    return va - VIRT_BASE


def rd32(kc: bytearray, va: int) -> int:
    return struct.unpack_from("<I", kc, off(va))[0]


def wr32(kc: bytearray, va: int, insn: int) -> None:
    struct.pack_into("<I", kc, off(va), insn)


def enc_bl(pc: int, tgt: int) -> int:
    d = (tgt - pc) >> 2
    assert -(1 << 25) <= d < (1 << 25)
    return 0x94000000 | (d & 0x3FFFFFF)


def enc_b(pc: int, tgt: int) -> int:
    d = (tgt - pc) >> 2
    assert -(1 << 25) <= d < (1 << 25)
    return 0x14000000 | (d & 0x3FFFFFF)


def enc_cbz_w0(pc: int, tgt: int) -> int:
    d = (tgt - pc) >> 2
    assert -(1 << 18) <= d < (1 << 18)
    return 0x34000000 | ((d & 0x7FFFF) << 5)


def enc_bne(pc: int, tgt: int) -> int:
    d = (tgt - pc) >> 2
    assert -(1 << 18) <= d < (1 << 18)
    return 0x54000000 | ((d & 0x7FFFF) << 5) | 0x1


def branch_target(pc: int, insn: int) -> int | None:
    """Target of an unconditional B/BL, else None."""
    if (insn & 0x7C000000) != 0x14000000:
        return None
    imm = insn & 0x3FFFFFF
    if imm & (1 << 25):
        imm -= 1 << 26
    return pc + imm * 4


def compile_shim(work: Path) -> tuple[bytes, dict[str, int]]:
    work.mkdir(parents=True, exist_ok=True)
    ld_script = work / "el1_shim.ld"
    ld_script.write_text(
        f"""
ENTRY(ravyn_arm64e_el1_shim)
SECTIONS {{
  . = {SHIM_VA:#x};
  .text : {{ *(.text.entry) *(.text.gicv2) *(.text*) *(.rodata*) }}
  /DISCARD/ : {{ *(.comment) *(.note*) *(.eh_frame*) }}
}}
"""
    )
    elf = work / "malum_el1_shim.elf"
    subprocess.run(
        [
            "aarch64-linux-gnu-gcc", "-ffreestanding", "-nostdlib", "-O2", "-Wall", "-Wextra",
            "-mcpu=cortex-a76", "-mgeneral-regs-only", "-fno-pic", "-fno-stack-protector", "-static", "-no-pie",
            "-Wl,--build-id=none", "-Wl,--no-warn-rwx-segments", "-Wl,-T," + str(ld_script),
            str(SRC / "malum_el1_shim.c"), "-o", str(elf),
        ],
        check=True,
    )
    sec_out = subprocess.run(
        ["aarch64-linux-gnu-objdump", "-h", str(elf)], capture_output=True, text=True, check=True
    ).stdout
    for line in sec_out.splitlines():
        if any(x in line for x in (".data ", ".bss ", ".got", ".dynamic", ".rela")):
            raise RuntimeError("EL1 shim must be pure .text/.rodata (RX-only); found: " + line)
    syms: dict[str, int] = {}
    nm_out = subprocess.run(
        ["aarch64-linux-gnu-nm", str(elf)], capture_output=True, text=True, check=True
    ).stdout
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    binf = work / "malum_el1_shim.bin"
    subprocess.run(["aarch64-linux-gnu-objcopy", "-O", "binary", str(elf), str(binf)], check=True)
    shim = binf.read_bytes()
    tramp_end = ((SHIM_VA + len(shim) + 63) & ~63) + TRAMP_COUNT * TRAMP_STRIDE
    if not shim or tramp_end > SHIM_VA + SHIM_REGION:
        raise RuntimeError(f"shim ({len(shim)} B) plus trampolines does not fit in {SHIM_REGION:#x} B")
    return shim, syms


def assemble_hw_crypt() -> bytes:
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        s_path = td_path / "hw_crypt.S"
        o_path = td_path / "hw_crypt.o"
        b_path = td_path / "hw_crypt.bin"
        s_path.write_text(ASM_HW_CRYPT)
        subprocess.run(["aarch64-linux-gnu-as", "-march=armv8.5-a", str(s_path), "-o", str(o_path)], check=True)
        subprocess.run(
            ["aarch64-linux-gnu-objcopy", "-O", "binary", "-j", ".text", str(o_path), str(b_path)],
            check=True,
        )
        syms: dict[str, int] = {}
        nm_out = subprocess.run(
            ["aarch64-linux-gnu-nm", str(o_path)], capture_output=True, text=True, check=True
        ).stdout
        for line in nm_out.splitlines():
            parts = line.split()
            if len(parts) == 3:
                syms[parts[2]] = int(parts[0], 16)
        code = bytearray(b_path.read_bytes())
    if len(code) > SZ_HW_CRYPT:
        raise RuntimeError(f"_hw_crypt replacement ({len(code)} B) exceeds {SZ_HW_CRYPT:#x} B slot")
    for sym, target in (
        ("bl_enc_key", VA_AES_ENC_KEY256),
        ("bl_enc_cbc", VA_AES_ENC_CBC),
        ("bl_dec_key", VA_AES_DEC_KEY256),
        ("bl_dec_cbc", VA_AES_DEC_CBC),
    ):
        pos = syms[sym]
        struct.pack_into("<I", code, pos, enc_bl(VA_HW_CRYPT + pos, target))
    while len(code) < SZ_HW_CRYPT:
        code += struct.pack("<I", 0xD503201F)
    return bytes(code)


def hook_block(syms: dict[str, int]) -> list[int]:
    """sleh_synchronous EC=0 callout: 0 -> return to EL0, 2 -> dispatch the data abort that the
    shim wrote into the saved state (reload esr/far into w20/x21, which the FALL_VA path uses),
    anything else -> normal EC=0 handling."""
    va = HOOK_VA
    return [
        0xAA1303E0,  # mov x0, x19            (saved state)
        0x2A1403E1,  # mov w1, w20            (esr)
        enc_bl(va + 8, syms["ravyn_arm64e_el1_shim"]),
        enc_cbz_w0(va + 12, RET_OK_VA),
        0x7100081F,  # cmp w0, #2
        enc_bne(va + 20, FALL_VA),
        0xB9400000 | ((SS_ESR_OFF // 4) << 10) | (19 << 5) | 20,  # ldr w20, [x19, #esr]
        0xF9400000 | ((SS_FAR_OFF // 8) << 10) | (19 << 5) | 21,  # ldr x21, [x19, #far]
        enc_b(va + 32, FALL_VA),
        0xD503201F,  # nop (unused slot)
    ]


def install(kc: bytearray, shim: bytes, syms: dict[str, int]) -> None:
    """Write shim, trampolines and the seven redirections. Callers verify site state first."""
    kc[off(SHIM_VA):off(SHIM_VA) + len(shim)] = shim
    tramp = (SHIM_VA + len(shim) + 63) & ~63
    pe_t, iar_t, eoir_t, irq_t = (tramp + i * TRAMP_STRIDE for i in range(TRAMP_COUNT))
    trampolines = {
        pe_t: [
            enc_bl(pe_t, syms["ravyn_gicv2_pe_fiq_init"]),
            enc_cbz_w0(pe_t + 4, pe_t + 12),  # GICv3 (0): run original instruction
            enc_b(pe_t + 8, 0xFFFFFE000A7F7C88),  # GICv2: pe_fiq_init epilogue
            PE_ORIG,
            enc_b(pe_t + 16, PE_VA + 4),
        ],
        iar_t: [
            0xF81F0FFE,  # str x30, [sp, #-16]!
            enc_bl(iar_t + 4, syms["ravyn_gic_read_iar0"]),
            0xAA0003F4,  # mov x20, x0
            0xF84107FE,  # ldr x30, [sp], #16
            0xD65F03C0,  # ret
        ],
        eoir_t: [
            0xF81F0FFE,  # str x30, [sp, #-16]!
            0xAA1403E0,  # mov x0, x20
            enc_bl(eoir_t + 8, syms["ravyn_gic_write_eoir0"]),
            0xF84107FE,  # ldr x30, [sp], #16
            0xD65F03C0,  # ret
        ],
        irq_t: [
            enc_bl(irq_t, syms["ravyn_gicv2_sleh_irq_hook"]),
            0xB4000040,  # cbz x0, +8 -> already handled
            enc_b(irq_t + 8, 0xFFFFFE000A0A7E40),  # handleInterrupt (x0 = interrupt controller)
            enc_b(irq_t + 12, 0xFFFFFE000A0A7E64),  # handled in the hook
        ],
    }
    for base, code in trampolines.items():
        kc[off(base):off(base) + TRAMP_STRIDE] = b"\0" * TRAMP_STRIDE
        for i, insn in enumerate(code):
            wr32(kc, base + i * 4, insn)
    wr32(kc, PE_VA, enc_b(PE_VA, pe_t))
    wr32(kc, IAR_VA, enc_bl(IAR_VA, iar_t))
    wr32(kc, EOIR_VA, enc_bl(EOIR_VA, eoir_t))
    wr32(kc, IRQ_VA, enc_b(IRQ_VA, irq_t))
    wr32(kc, INIT_DIST_VA, enc_b(INIT_DIST_VA, syms["ravyn_gicv2_init_dist"]))
    wr32(kc, INIT_CPU_VA, enc_b(INIT_CPU_VA, syms["ravyn_gicv2_init_cpu"]))
    for i, insn in enumerate(hook_block(syms)):
        wr32(kc, HOOK_VA + i * 4, insn)


def check_fresh(kc: bytearray) -> None:
    for va, exp in ((PE_VA, PE_ORIG), (IAR_VA, IAR_ORIG), (EOIR_VA, EOIR_ORIG), (IRQ_VA, IRQ_ORIG)):
        got = rd32(kc, va)
        if got != exp:
            raise RuntimeError(f"unexpected original instruction at {va:#x}: {got:#010x} != {exp:#010x}")


def check_injected(kc: bytearray) -> int:
    """Verify every site branches into the shim region; return the end of the old trampolines."""
    lo, hi = SHIM_VA, SHIM_VA + SHIM_REGION
    for va in (PE_VA, IAR_VA, EOIR_VA, IRQ_VA, INIT_DIST_VA, INIT_CPU_VA, HOOK_VA + 8):
        tgt = branch_target(va, rd32(kc, va))
        if tgt is None or not lo <= tgt < hi:
            raise RuntimeError(f"site {va:#x} does not branch into the shim region; refusing --reinject")
    old_hook = [rd32(kc, HOOK_VA + i * 4) for i in range(HOOK_SLOTS)]
    if old_hook[0:2] != [0xAA1303E0, 0x2A1403E1]:
        raise RuntimeError("sleh_synchronous hook block is not a shim hook; refusing --reinject")
    old_tramps = [branch_target(va, rd32(kc, va)) for va in (PE_VA, IAR_VA, EOIR_VA, IRQ_VA)]
    if old_tramps != [old_tramps[0] + i * TRAMP_STRIDE for i in range(TRAMP_COUNT)]:
        raise RuntimeError(f"unexpected old trampoline layout {[hex(t) for t in old_tramps]}")
    return old_tramps[-1] + TRAMP_STRIDE


# halt_all_cpus(reboot), found by its two printf strings: PSCI SYSTEM_RESET (reboot) or SYSTEM_OFF via the EL2 stub, which forwards them
# to firmware. vma2's platform halt/restart targets a virtual power device the Pi does not have.
HALT_PSCI = (
    0xAA0003E1,  # mov  x1, x0
    0xD2800100,  # movz x0, #0x0008
    0xF2B08000,  # movk x0, #0x8400, lsl #16   (PSCI SYSTEM_OFF 0x84000008)
    0x34000041,  # cbz  w1, 1f
    0x91000400,  # add  x0, x0, #1             (PSCI SYSTEM_RESET 0x84000009)
    0xD4000002,  # 1: hvc #0
    0x14000000,  # b .
)


TEXT_EXEC_OFF, TEXT_EXEC_SIZE = 0x00F94000, 0x028D0000  # malum_xlate.py VMA2_TEXT_EXEC_*


def find_function_by_strings(kc: bytes, needles: tuple[bytes, ...],
                              text_off: int = TEXT_EXEC_OFF, text_size: int = TEXT_EXEC_SIZE) -> int:
    """VA of the one function (PACIBSP start) that ADRP+ADD-references every needle string.

    Release kernelcaches export only KPI symbols, so unexported functions are located this way.
    """
    targets: dict[int, int] = {}  # string VA -> needle index
    for idx, needle in enumerate(needles):
        pos = kc.find(needle)
        while pos >= 0:
            targets[VIRT_BASE + pos] = idx
            pos = kc.find(needle, pos + 1)
    if {targets[va] for va in targets} != set(range(len(needles))):
        raise RuntimeError(f"not all of {needles} are present in the kernelcache")
    pages = {va & ~0xFFF for va in targets}

    funcs: list[set[int]] = [set() for _ in needles]
    words = memoryview(kc)[text_off : text_off + text_size].cast("I")
    for i in range(len(words) - 1):
        w = words[i]
        if (w & 0x9F000000) != 0x90000000:  # ADRP
            continue
        pc = VIRT_BASE + text_off + i * 4
        imm = (((w >> 5) & 0x7FFFF) << 2) | ((w >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        page = (pc & ~0xFFF) + (imm << 12)
        if page not in pages:
            continue
        add = words[i + 1]
        rd = w & 31
        if (add & 0xFFC00000) != 0x91000000 or (add >> 5) & 31 != rd:  # ADD Xd, Xd, #imm12
            continue
        idx = targets.get(page + ((add >> 10) & 0xFFF))
        if idx is None:
            continue
        for back in range(i, max(i - 0x100, -1), -1):
            if words[back] == 0xD503237F:  # PACIBSP
                funcs[idx].add(VIRT_BASE + text_off + back * 4)
                break
    words.release()
    common = set.intersection(*funcs)
    if len(common) != 1:
        raise RuntimeError(f"expected one function referencing {needles}, found {sorted(hex(v) for v in common)}")
    return common.pop()


def one_time_patches(kc: bytearray, halt_va: int) -> None:
    """Boot patches applied once to a fresh kernelcache (not shim relocation)."""
    def patch(va: int, expect: int, new_words: tuple[int, ...]) -> None:
        got = rd32(kc, va)
        if got != expect:
            raise RuntimeError(f"unexpected instruction at {va:#x}: {got:#010x} != {expect:#010x}")
        struct.pack_into(f"<{len(new_words)}I", kc, off(va), *new_words)

    # Deferred IPIs on AppleARMGICv2: cbnz w2, panic -> nop (immediate SGI #1); cancelDeferredIPI -> ret
    patch(0xFFFFFE0007FB0574, 0x35000242, (0xD503201F,))
    wr32(kc, 0xFFFFFE0007FB1408, 0xD65F03C0)
    # Standard ARM GICv2m MSI_TYPER (bit 31 clear) accepted by AppleVirtualPlatformPCIEMSIController
    patch(0xFFFFFE0008AACA64, 0x36F80468, (0xD503201F,))
    # IOPCIDevice::extendedFindPCICapability: always walk the real capability list
    patch(0xFFFFFE000952D1B8, 0xB40002C9, (0x14000016,))
    # SECURITY: SIP off except the kernel debugger bit (csr_active_config = 0x1ff7; with 0x8 the debug=0x14e
    # boot-arg takes effect and boot hangs), sealed-root hash authentication off, and the
    # mandatory sealed root snapshot lookup skipped. These remove integrity guarantees of a stock boot.
    struct.pack_into("<I", kc, off(0xFFFFFE000794A3F8), 0x1FF7)
    # csr_bootstrap zeroes csr_active_config before reading /chosen/asmb/lp-sip0 (absent here); keep 0x1ff7
    patch(0xFFFFFE000A84A814, 0xB903FA9F, (0xD503201F,))
    patch(0xFFFFFE0009BCC3EC, 0xD503237F, (0x52800000, 0xD65F03C0))
    patch(0xFFFFFE0009BD431C, 0x360016C0, (0xD503201F,))
    # __darwin_trap_ignition_get_blob: return ENOENT instead of waiting forever for an AVP/SEP blob
    patch(0xFFFFFE000844C74C, 0xD503237F, (0x52800040, 0xD65F03C0))
    # SECURITY: cs_validate_page accepts pages the shim rewrote in place (it would otherwise mark them
    # tainted and fail with EBADMACHO). This also hides any other modification of those pages.
    patch(0xFFFFFE000A52FE20, 0x340003C0, (0x1400001E,))
    # waitQuiet timeouts shortened (di_root_ramfile_init -1 -> ~1 s, post-mountroot 30 s -> ~1 s)
    patch(0xFFFFFE000A7BD7C0, 0x92800001, (0xD2A80001,))
    patch(0xFFFFFE000A7E811C, 0xD2958001, (0xD2A80001, 0xD503201F, 0xD503201F))
    # Skip blocking SecureRootName/xART callback and ARV rootvp check (ephemeral RestoreRamDisk)
    patch(0xFFFFFE000A474EDC, 0x940D1D9F, (0xD503201F,))
    patch(0xFFFFFE000A475128, 0x35004168, (0xD503201F,))

    # --- AppleVPKeyStore / XART / AppleKeyStore (ported from patch_boot26_full.py, bench-only
    #     patcher). Without these, userspace boot blocks forever waiting on keystore/SEAL/XART
    #     services that do not exist on non-Apple silicon; the symptom is a silent hang with no
    #     panic after ignition starts (e.g. at "cryptex1 sniff"). Every site is byte-verified.
    # _avp_late_init+0x74: skip waitForMatchingService("AppleVirtualPlatformSealedRegisters", -1)
    VA_LATE_INIT = 0xFFFFFE00089A86A8
    VA_LATE_INIT_EPILOGUE = 0xFFFFFE00089A878C
    if rd32(kc, VA_LATE_INIT) != 0xF0FF52A0:
        raise RuntimeError(f"unexpected _avp_late_init instruction at {VA_LATE_INIT:#x}")
    wr32(kc, VA_LATE_INIT, enc_b(VA_LATE_INIT, VA_LATE_INIT_EPILOGUE))
    # xART callPlatformFunction(..., waitForFunction = TRUE) -> FALSE at four call sites
    for va in (0xFFFFFE00089A8B48, 0xFFFFFE00089A8BDC, 0xFFFFFE00089A8C70, 0xFFFFFE00089A8D04):
        if rd32(kc, va) != 0x52800022:
            raise RuntimeError(f"unexpected xART waitForFunction site at {va:#x}")
        wr32(kc, va, 0x52800002)
    # AppleVirtualPlatformXART keeps xART seeds in memory only, with an all-zero derivation key:
    # NOP the calls to initialize_key, load and save, which wait forever for IOAESAccelerator and
    # AppleNVMeEAN (absent on BCM2712) under the xART gate and hang every AppleKeyStore client.
    for va, expect in ((0xFFFFFE0008AAE410, 0x97FFFC78), (0xFFFFFE0008AAE428, 0x97FFFCD0),
                       (0xFFFFFE0008AAE4C8, 0x97FFFD7D)):
        patch(va, expect, (0xD503201F,))
    # AppleImage4::start: skip kmod_expert_finalize, which waits forever for IOAESAccelerator under the expert
    # lock, so AppleImage4 registers and IOKit can go quiet (InterfaceNamer otherwise times out after 240 s)
    patch(0xFFFFFE000844379C, 0x94003509, (0xD503201F,))
    # AppleKeyStore::secureRoot+4: return false (skip blocking SecureRootName callback wait)
    VA_SECURE_ROOT = 0xFFFFFE00089AE00C
    if (rd32(kc, VA_SECURE_ROOT), rd32(kc, VA_SECURE_ROOT + 4)) != (0xD503237F, 0xA9BD57F6):
        raise RuntimeError(f"unexpected AppleKeyStore::secureRoot at {VA_SECURE_ROOT:#x}")
    wr32(kc, VA_SECURE_ROOT, 0x52800000)      # mov w0, #0
    wr32(kc, VA_SECURE_ROOT + 4, 0xD65F03C0)  # ret
    # _hw_crypt: clean-room AES-256-CBC via corecrypto instead of waiting on IOAESAccelerator.
    if tuple(rd32(kc, VA_HW_CRYPT + i * 4) for i in range(3)) != (0xD503245F, 0xD503237F, 0xD102C3FF):
        raise RuntimeError(f"unexpected _hw_crypt prologue at {VA_HW_CRYPT:#x}")
    hw_crypt = assemble_hw_crypt()
    kc[off(VA_HW_CRYPT):off(VA_HW_CRYPT) + len(hw_crypt)] = hw_crypt
    patch(halt_va, 0xD503237F, HALT_PSCI)  # pacibsp

    # Allow mount(2) under protected system paths. libignition (pid 1) mounts
    # /System/Volumes/Preboot before the rest of the boot; the sandbox "System
    # Policy" file-mount rule (op 23) denies it with EPERM, so ignition logs
    # "preboot: failed to mount preboot: 13" and never gets a usable Cryptex.
    # _hook_mount_check_mount is the single MACF entry point for mount checks;
    # return "allowed". Scoped to mount checks only (open/exec/etc. still
    # evaluated). Removal criterion: once the SSV/ASP trust chain and
    # platform-binary mount entitlements are implemented on this port.
    VA_HOOK_MOUNT = 0xFFFFFE00099DEEF8
    if (rd32(kc, VA_HOOK_MOUNT), rd32(kc, VA_HOOK_MOUNT + 4)) != (0xD503245F, 0xD503237F):
        raise RuntimeError(f"unexpected _hook_mount_check_mount prologue at {VA_HOOK_MOUNT:#x}")
    if rd32(kc, 0xFFFFFE00099DF020) != 0x528002E8:  # mov w8, #23 (file-mount op id)
        raise RuntimeError("unexpected file-mount op id in _hook_mount_check_mount")
    wr32(kc, VA_HOOK_MOUNT, 0x52800000)      # mov w0, #0
    wr32(kc, VA_HOOK_MOUNT + 4, 0xD65F03C0)  # ret

    # /chosen/boot-uuid: XNU logs it and publishes the "boot-uuid" IOResources
    # value (ignition reads that resource as its volume-group UUID), then roots
    # via the boot-uuid-media resource match. That match never fires on this
    # port (the IOBSD resource is absent => 60 s timeout => recovery reboot),
    # so branch over the matching setup to the cleanup label that leaves both
    # matching and mediaProperty NULL: the resource stays published and XNU
    # roots via rd=... as before.
    VA_BOOT_UUID_CBZ = 0xFFFFFE000A7BB3F8
    if rd32(kc, VA_BOOT_UUID_CBZ) != 0xB4007DE0:  # cbz x0, #4028
        raise RuntimeError(f"unexpected branch at {VA_BOOT_UUID_CBZ:#x}")
    wr32(kc, VA_BOOT_UUID_CBZ, 0x1400001A)       # b 0xa7bb460 (zero matching+mediaProperty)

    # Image4 manifest evaluation (used by libignition's cryptex graft to load
    # the cryptex trust cache): the virtual boot environment carries no device
    # identity (BORD/CHIP/ECID/nonces are zero in the stock vma2 DT), so the
    # manifest signature/identity evaluation fails (-1, 17) and the trust cache
    # load aborts with errno 89. Treat manifest evaluation as successful.
    # Removal criterion: once real device identity/nonce provisioning exists.
    VA_ENV_EVAL_MANIFEST = 0xFFFFFE00099573E8
    if (rd32(kc, VA_ENV_EVAL_MANIFEST), rd32(kc, VA_ENV_EVAL_MANIFEST + 4)) != (0xD503245F, 0xD503237F):
        raise RuntimeError(f"unexpected environmentEvaluateManifestWithContext prologue at {VA_ENV_EVAL_MANIFEST:#x}")
    wr32(kc, VA_ENV_EVAL_MANIFEST, 0x52800000)      # mov w0, #0 (success)
    wr32(kc, VA_ENV_EVAL_MANIFEST + 4, 0xD65F03C0)  # ret
    # Same identity problem one level down: payload ("trcs" trust cache)
    # signature/identity evaluation fails (-1, 18). Treat it as successful.
    VA_ENV_EVAL_PAYLOAD = 0xFFFFFE0009957968
    if (rd32(kc, VA_ENV_EVAL_PAYLOAD), rd32(kc, VA_ENV_EVAL_PAYLOAD + 4)) != (0xD503245F, 0xD503237F):
        raise RuntimeError(f"unexpected environmentEvaluatePayloadWithContext prologue at {VA_ENV_EVAL_PAYLOAD:#x}")
    wr32(kc, VA_ENV_EVAL_PAYLOAD, 0x52800000)      # mov w0, #0 (success)
    wr32(kc, VA_ENV_EVAL_PAYLOAD + 4, 0xD65F03C0)  # ret


def main() -> None:
    work_default = Path(os.environ.get("MALUM_WORK_DIR", "build/work"))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--kc-in", type=Path, default=work_default / "vma2_arm64.img")
    ap.add_argument("--kc-out", type=Path, default=work_default / "vma2_arm64_e.img")
    ap.add_argument("--work-dir", type=Path, default=work_default)
    ap.add_argument("--reinject", action="store_true",
                    help="replace the shim in a kernelcache that already has one injected")
    args = ap.parse_args()

    shim, syms = compile_shim(args.work_dir)
    kc = bytearray(args.kc_in.read_bytes())
    if args.reinject:
        old_end = check_injected(kc)
        kc[off(SHIM_VA):off(old_end)] = b"\0" * (old_end - SHIM_VA)
        install(kc, shim, syms)
    else:
        check_fresh(kc)
        install(kc, shim, syms)
        one_time_patches(kc, find_function_by_strings(bytes(kc), (b"MACH Reboot\n\0", b"CPU halted\n\0")))

    tmp = args.kc_out.with_name(args.kc_out.name + ".tmp")
    tmp.write_bytes(kc)
    os.replace(tmp, args.kc_out)
    tramp = (SHIM_VA + len(shim) + 63) & ~63
    print(f"[EL1-SHIM] {len(shim)} B @ {SHIM_VA:#x}, trampolines @ {tramp:#x}, "
          f"{'reinjected' if args.reinject else 'injected'} -> {args.kc_out}")


if __name__ == "__main__":
    main()
