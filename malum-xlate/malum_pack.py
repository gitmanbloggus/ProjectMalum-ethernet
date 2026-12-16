#!/usr/bin/env python3
"""Package Apple macOS 27.2.1 (26B131) vma2 + Pure-EL1 (e)/GICv2 shim + 4-Core EL2 Stub
into a bare-metal Raspberry Pi 5 (BCM2712) netbootable kernel_2712.img!

Memory layout on physical Raspberry Pi 5 (8 GB, clean upper RAM 0x40000000..0x1ffffffff):
  - 0x00080000 : Pi 5 EEPROM loads kernel_2712.img (~78 MiB, ends < 0x05000000)
  - 0x06000000 : VideoCore Property Mailbox request/response buffer (144 B)
  - 0x40080000 : vma2_el2_pi5.bin (9.6 KiB, HCR_EL2.VM=0 pure-EL1 boot stub)
  - 0x42FE4000 : PHYS_BASE & External TrustCache (23.3 KiB, < segLOWEST!)
  - 0x43004000 : vma2_arm64_e.img (81.67 MB static arm64e->v8.2 + 3.2 KiB EL1 (e)/GICv2 shim)
  - 0x48200000 : vma2_pi5.dt (Apple DeviceTree patched for BCM2712 GIC-400 + RP1 PL011 + 54 MHz)
  - 0x48280000 : vma2_boot_args.bin (populated with real HDMI framebuffer from VC Mailbox!)
  - 0x48400000 : Optional APFS Restore RAMDisk (if --ramdisk passed via initramfs @ 0x10000000)
"""
import argparse, os, shutil, struct, subprocess, sys, tempfile
from pathlib import Path

if os.environ.get("MALUM_PROBES_DIR"): sys.path.insert(0, os.environ["MALUM_PROBES_DIR"])
from appledt import DeviceTree, Property
from nvram import NVRAMBootSpec, empty_bank
from trustcache import build_external_tc, unwrap_im4p

SRC   = Path(__file__).resolve().parent
WORK  = Path(os.environ.get("MALUM_WORK_DIR", "build/work"))
DT_IN = Path(os.environ.get("MALUM_DOWNLOADS_DIR", "build/downloads/macos27-27.2.1-26B131")) / "DeviceTree.vma2macosap.bin"
KC_IMG = WORK / "vma2_arm64_e.img"
ROOT_MATCH_SYSTEM = (b"<dict><key>IOProviderClass</key><string>AppleAPFSVolume</string><key>IOPropertyMatch</key>"
                     b"<dict><key>Role</key><array><string>System</string></array></dict></dict>\x00")
TC_IMG = WORK / "ramdisk.trustcache.ext"
RD_IMG = WORK / "ramdisk_gpt.raw"

STAGE_ADDR      = 0x00080000
MBOX_BUF_PA     = 0x06000000
INITRD_STAGE_PA = 0x08000000  # Optional 358 MiB initramfs staging (if used)
CONSOLE_UART_PA = {"rp1": 0x1c00030000, "debug": 0x107d001000}  # RP1 UART0 (GPIO14/15), J14 debug UART
ARM_IO_BASE     = 0x1000000000
VC_MBOX_PA      = 0x107c013880

EL2_PA    = 0x40080000
PHYS_BASE = 0x42F04000
VIRT_BASE = 0xfffffe0006F04000
MEM_SIZE  = 0xBC000000        # ~2.93 GiB (safe on both 4 GB & 8 GB Pi 5; expandable to 7 GiB)
TC_PA     = 0x42F04000
KC_PA     = 0x43004000
DT_PA     = 0x48200000
BA_PA     = 0x48280000
RD_PA     = 0x48400000

def align64(x): return (x + 63) & ~63

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, default=WORK / "kernel_2712_macos27.img")
    ap.add_argument("--deploy-tftp", action="store_true", help="Backup Big Sur & deploy to pi5-tftp/kernel_2712.img")
    ap.add_argument("--with-ramdisk", action="store_true", help="Stage 358 MiB APFS ramdisk via initramfs @ 0x10000000")
    ap.add_argument("--el2-ramdisk-check", action="store_true",
                    help="EL2 verifies the staged ramdisk copy at boot (diagnostic; off by default)")
    ap.add_argument("--cpus", type=int, default=4)
    ap.add_argument("--keep-rtc", action="store_true", default=True, help="Keep pl031-rtc mapped to BCM2712 SYS_TIMER (required by bsd_init)")
    ap.add_argument("--mem-gb", type=int, default=7, choices=[3, 7], help="3 GiB (safe) or 7 GiB (Pi 5 8 GB full RAM)")
    ap.add_argument("--trustcache", type=Path, default=None, help="Single raw or IM4P TrustCache file (default: WORK/ramdisk.trustcache.ext)")
    ap.add_argument("--trustcaches", default="", help="Comma-separated list of raw/IM4P TrustCache files to combine into a multi-module External TrustCache")
    ap.add_argument("--extra-bins", default="", help="Comma-separated list of ad-hoc signed Mach-O binaries whose CDHashes are injected into TrustCache v2 Module 0")
    ap.add_argument("--extra-cdhashes", default="", help="Comma-separated list of raw 40-hex-char SHA-256 CDHashes to inject into TrustCache v2 Module 0")
    ap.add_argument("--root-dev", default="",
                    help="BSD root device, e.g. disk0s3, or 'system' to match the APFS System-role volume")
    ap.add_argument("--console", choices=sorted(CONSOLE_UART_PA), default="rp1",
                    help="serial console: rp1 (GPIO14/15, default) or debug (J14 3-pin connector)")
    ap.add_argument("--extra-args", default="ravyn_pi5=1", help="Extra XNU boot-args (default: ravyn_pi5=1)")
    ap.add_argument("--random-seed", default=None,
                    help="512 hex chars fixing the DT random-seed property; for reproducible/"
                         "test builds only (default: fresh os.urandom(256) per image)")
    ap.add_argument("--preboot-uuid", default=None,
                    help="ASCII volume-group UUID written to DT chosen/apfs-preboot-uuid; "
                         "ignition reads this as its preboot group directory name")
    args = ap.parse_args()

    if args.preboot_uuid is not None:
        u = args.preboot_uuid
        parts = u.split("-")
        if len(parts) != 5 or [len(x) for x in parts] != [8, 4, 4, 4, 12] or \
                any(c not in "0123456789abcdefABCDEF" for x in parts for c in x):
            raise SystemExit("ERROR: --preboot-uuid must be a UUID (8-4-4-4-12 hex), got %r" % u)

    if args.random_seed is None:
        dt_random_seed = os.urandom(256)
    else:
        try:
            dt_random_seed = bytes.fromhex(args.random_seed)
        except ValueError:
            raise SystemExit("ERROR: --random-seed must be hexadecimal")
        if len(dt_random_seed) != 256:
            raise SystemExit(
                f"ERROR: --random-seed must encode 256 bytes (512 hex chars), got {len(dt_random_seed)}"
            )

    uart_pa = CONSOLE_UART_PA[args.console]
    mem_size = 0x1BC000000 if args.mem_gb == 7 else MEM_SIZE
    fb_width, fb_height, fb_stride, fb_reserve = 1024, 768, 4096, 4 * 1024 * 1024
    fb_fallback_pa = PHYS_BASE + mem_size - fb_reserve
    managed_mem = mem_size - fb_reserve

    # 1. Compile vma2_el2_pi5.bin with -DTARGET_PI5 (RP1 UART0 @ 0x1c00030000 + Aff1 PSCI)
    ld_script = SRC / "malum_el2.ld"
    subprocess.run([
        "aarch64-linux-gnu-gcc", "-ffreestanding", "-nostdlib", "-Os", "-Wall", "-Wextra", "-Werror", "-mcpu=cortex-a76",
        "-DTARGET_PI5", f"-DMALUM_UART_BASE={uart_pa:#x}ULL", "-Wl,-T," + str(ld_script),
        *(["-DMALUM_EL2_RAMDISK_CHECK"] if args.el2_ramdisk_check else []),
        str(SRC / "malum_el2.S"), str(SRC / "malum_el2.c"),
        "-o", str(WORK / "vma2_el2_pi5.elf")
    ], check=True)
    subprocess.run([
        "aarch64-linux-gnu-objcopy", "-O", "binary",
        str(WORK / "vma2_el2_pi5.elf"), str(WORK / "vma2_el2_pi5.bin")
    ], check=True)
    el2_blob = (WORK / "vma2_el2_pi5.bin").read_bytes()
    print(f"[PI5-M27] Built vma2_el2_pi5.bin: {len(el2_blob)} bytes")

    # 2. Patch Apple DeviceTree.vma2macosap.bin for REAL Raspberry Pi 5 (BCM2712)
    dt = DeviceTree(DT_IN.read_bytes())
    for line in dt.resolve_placeholders():
        print(f"[PI5-M27] DT placeholder {line}")

    def _macho_cdhashes(bin_path: Path) -> list:
        import hashlib
        b = bin_path.read_bytes()
        magic = struct.unpack_from("<I", b, 0)[0]
        slices = []
        if magic in (0xBEBAFECA, 0xCAFEBABE):  # FAT_MAGIC (big-endian on disk)
            nfat = struct.unpack_from(">I", b, 4)[0]
            for i in range(nfat):
                _cpu, _sub, soff, ssz, _al = struct.unpack_from(">IIIII", b, 8 + i * 20)
                slices.append(b[soff : soff + ssz])
        elif magic == 0xFEEDFACF:
            slices.append(b)
        else:
            raise AssertionError(f"Not 64-bit LE or Fat Mach-O: {bin_path} (magic={magic:#x})")

        hashes = []
        for sb in slices:
            assert struct.unpack_from("<I", sb, 0)[0] == 0xFEEDFACF, f"Slice not 64-bit LE Mach-O: {bin_path}"
            ncmds = struct.unpack_from("<I", sb, 16)[0]
            off = 32
            cs_off = cs_sz = 0
            for _ in range(ncmds):
                cmd, cmdsz = struct.unpack_from("<II", sb, off)
                if cmd == 0x1D:  # LC_CODE_SIGNATURE
                    cs_off, cs_sz = struct.unpack_from("<II", sb, off + 8)
                    break
                off += cmdsz
            assert cs_off and cs_sz, f"No LC_CODE_SIGNATURE in {bin_path}"
            sb_magic, sb_len, sb_cnt = struct.unpack_from(">III", sb, cs_off)
            assert sb_magic == 0xFADE0CC0, f"Not CSMAGIC_EMBEDDED_SIGNATURE in {bin_path}"
            found = False
            for i in range(sb_cnt):
                btype, boff = struct.unpack_from(">II", sb, cs_off + 12 + i * 8)
                cd_pos = cs_off + boff
                cd_magic, cd_len = struct.unpack_from(">II", sb, cd_pos)
                if cd_magic == 0xFADE0C02:  # CSMAGIC_CODEDIRECTORY
                    hashes.append(hashlib.sha256(sb[cd_pos : cd_pos + cd_len]).digest()[:20])
                    found = True
                    break
            if not found:
                raise RuntimeError(f"No CodeDirectory found in {bin_path}")
        return hashes

    if args.trustcaches:
        # build_external_tc merges all-v2 inputs into one sorted module so XNU
        # loads 100% of entries, and packs mixed v1/v2 inputs as at most two modules.
        mod_paths = [Path(p.strip()) for p in args.trustcaches.split(",") if p.strip()]
        extra_hashes: list[bytes] = []
        if args.extra_bins:
            for bp in [Path(x.strip()) for x in args.extra_bins.split(",") if x.strip()]:
                for cdh in _macho_cdhashes(bp):
                    extra_hashes.append(cdh)
                    print(f"[PI5-M27] Added TrustCache CDHash for {bp.name}: {cdh.hex()}")
        if args.extra_cdhashes:
            for hx in [x.strip() for x in args.extra_cdhashes.split(",") if x.strip()]:
                try:
                    cdh = bytes.fromhex(hx)
                except ValueError:
                    raise SystemExit(f"ERROR: invalid CDHash hex: {hx!r}")
                if len(cdh) != 20:
                    raise SystemExit(f"ERROR: CDHash must be 20 bytes (40 hex chars): {hx!r}")
                extra_hashes.append(cdh)
                print(f"[PI5-M27] Added raw TrustCache CDHash: {cdh.hex()}")
        tc_blob = build_external_tc([p.read_bytes() for p in mod_paths], extra_hashes)
        n_mods, first_off = struct.unpack_from("<II", tc_blob, 0)
        if n_mods == 1 and struct.unpack_from("<I", tc_blob, first_off)[0] == 2:
            n_entries = struct.unpack_from("<I", tc_blob, first_off + 20)[0]
            print(f"[PI5-M27] Merged {len(mod_paths)} TrustCache v2 files -> 1 module ({n_entries:,} entries, {len(tc_blob):,} B)")
        else:
            print(f"[PI5-M27] Packed {len(mod_paths)} TrustCache modules into {n_mods} module(s) ({len(tc_blob):,} B)")
    elif args.trustcache is not None:
        raw_tc = unwrap_im4p(args.trustcache.read_bytes())
        tc_blob = struct.pack("<II", 1, 8) + raw_tc if (len(raw_tc) >= 4 and struct.unpack_from("<I", raw_tc, 0)[0] in (1, 2)) else raw_tc
    else:
        tc_blob = TC_IMG.read_bytes()
    assert len(tc_blob) <= (KC_PA - TC_PA), f"TrustCache too large: {len(tc_blob)}"
    kc_blob = KC_IMG.read_bytes()
    rd_sz = RD_IMG.stat().st_size if args.with_ramdisk else 0
    top_kd = (((RD_PA + rd_sz) if rd_sz else (BA_PA + 0x10000)) + 0x3fffff) & ~0x3fffff

    PI5_FREQ = 54000000  # BCM2712 54 MHz ARM Generic Timer crystal!
    dt.set_u32("/device-tree", "clock-frequency", PI5_FREQ)
    dt.set("/device-tree", "platform-name", b"vma2macos\x00")
    dt.put_u64("/device-tree/chosen", "dram-base", PHYS_BASE)
    dt.put_u64("/device-tree/chosen", "dram-size", managed_mem)
    dt.put("/device-tree/chosen", "random-seed", dt_random_seed)
    dt.put("/device-tree/chosen", "protected-data-access", bytes(4))
    dt.put("/device-tree/chosen", "sepfw-load-at-boot", bytes(4))
    # Pi 5 has no Apple SEP / iBoot System Container (iSC): DELETE has-xart completely
    # (IOKit deserializes 4-byte DT props as non-NULL OSData even if 0x00000000!) so
    # apfs_boot_util (mount-phase-1) cleanly skips the iSC xART volume mount!
    dt.nodes.get("/device-tree/defaults", {}).pop("has-xart", None)
    dt.nodes.get("/device-tree/defaults", {}).pop("force-sep-nonce", None)
    dt.nodes.get("/device-tree/filesystems-props", {}).pop("isc_size", None)
    nv_spec = NVRAMBootSpec(format="chrp-v2", bank_size=0x4000, bank_count=1, common_end=0x2000)
    dt.put("/device-tree/chosen", "nvram-proxy-data", empty_bank(nv_spec))
    dt.put("/device-tree/chosen", "nvram-bank-size", struct.pack("<I", 0x4000))
    dt.put("/device-tree/chosen", "nvram-bank-count", struct.pack("<I", 1))
    dt.put("/device-tree/chosen", "nvram-current-bank", struct.pack("<I", 0))
    dt.put("/device-tree/chosen", "nvram-total-size", struct.pack("<I", 0x4000))
    dt.set("/device-tree/memory", "reg", struct.pack("<QQ", PHYS_BASE, managed_mem))
    dt.put("/device-tree/chosen/memory-map", "TrustCache", struct.pack("<QQ", TC_PA, len(tc_blob)))
    dt.put("/device-tree/chosen/memory-map", "Framebuffer", struct.pack("<QQ", fb_fallback_pa, fb_reserve))

    if rd_sz:
        dt.put("/device-tree/chosen", "boot-ramdmg-size", struct.pack("<Q", rd_sz))
        dt.put("/device-tree/chosen", "boot-ramdmg-extents", struct.pack("<QQ", RD_PA, rd_sz))
        dt.put("/device-tree/chosen", "apfs-preboot-uuid", b"D10C5F4D-49C2-499F-96A2-16C7463AC473\x00")
    elif args.preboot_uuid:
        # Both properties are set as the QEMU RAMDisk DT does; ignition reports
        # chosen/boot-uuid as its "volume group uuid" and uses it for the preboot
        # group directory name.
        dt.put("/device-tree/chosen", "boot-uuid", args.preboot_uuid.encode() + b"\x00")
        dt.put("/device-tree/chosen", "apfs-preboot-uuid", args.preboot_uuid.encode() + b"\x00")
    if args.root_dev == "system":
        # IOFindBSDRoot prefers this over rd=; APFS container numbering (iSC vs main) varies between boots
        dt.put("/device-tree/chosen", "root-matching", ROOT_MATCH_SYSTEM)

    # About This Mac name and Chip; put: the stock /product node has no product-soc-name
    dt.set("/device-tree/product", "product-name", b"Raspberry Pi 5\x00")
    dt.set("/device-tree/product", "product-description", b"Raspberry Pi 5 running Project Malum\x00")
    dt.put("/device-tree/product", "product-soc-name", b"Broadcom BCM2712\x00")

    # 4 Cortex-A76 cores (vmpidr_el2 virtualizes MPIDR=0..3 so cpuN/reg stays 0..3!)
    for i in range(4, 32):
        p_cpu = f"/device-tree/cpus/cpu{i}"
        if p_cpu in dt.nodes:
            del dt.nodes[p_cpu]
            if p_cpu in dt.children.get("/device-tree/cpus", []):
                dt.children["/device-tree/cpus"].remove(p_cpu)
    for i in range(4):
        p_cpu = f"/device-tree/cpus/cpu{i}"
        dt.set(p_cpu, "timebase-frequency", struct.pack("<Q", PI5_FREQ))
        dt.set(p_cpu, "clock-frequency", struct.pack("<Q", 2700000000))
        dt.set(p_cpu, "fixed-frequency", struct.pack("<Q", PI5_FREQ))
        dt.set(p_cpu, "state", b"running\x00" if i == 0 else b"waiting\x00")

    # BCM2712 + RP1 high-MMIO /arm-io window: 0x10_0000_0000 .. 0x1f_ffff_ffff
    dt.set("/device-tree/arm-io", "ranges", struct.pack("<QQQ", 0, 0x1000000000, 0x1000000000))
    dt.set("/device-tree/arm-io/uart0", "reg", struct.pack("<QQ", uart_pa - ARM_IO_BASE, 0x1000))
    dt.set("/device-tree/arm-io/gic", "compatible", b"ARM,gicv2\x00")
    dt.set("/device-tree/arm-io/gic", "reg", struct.pack("<QQQQ", 0x7fff9000, 0x1000, 0x7fffa000, 0x2000))  # GIC-400!

    # Keep Apple's paravirtual IOSurface mapper from matching this node: its
    # reg translates through arm-io/ranges onto real BCM2712 MMIO, which
    # corrupts hardware state and stops interrupts arriving on all cores.
    if "/device-tree/arm-io/iosurface-mapper" in dt.nodes:
        dt.set("/device-tree/arm-io/iosurface-mapper", "compatible", b"malum-disabled,iosurface-disabled\x00")

    drops = ["pcie", "aes", "avp-ctrr", "avp-rtc", "avp-sealed-registers", "gfx", "pl061-buttons", "pvpanic"]
    if not args.keep_rtc:
        drops.append("pl031-rtc")
    else:
        dt.set("/device-tree/arm-io/pl031-rtc", "reg", struct.pack("<QQ", 0x7c003000, 0x1000))
    for drop in drops:
        dp = f"/device-tree/arm-io/{drop}"
        if dp in dt.children.get("/device-tree/arm-io", []):
            dt.children["/device-tree/arm-io"].remove(dp)
            del dt.nodes[dp]
    if "/device-tree/port-virtual-1" in dt.children.get("/device-tree", []):
        dt.children["/device-tree"].remove("/device-tree/port-virtual-1")
        del dt.nodes["/device-tree/port-virtual-1"]

    # Register display-subsystem node under /arm-io so IOMobileFramebuffer.framework's
    # getDisplayListNumber() counts Ref_FB = 1 and matches RavynPi5MobileFramebuffer!
    disp_path = "/device-tree/arm-io/disp0"
    dt.nodes[disp_path] = {
        "name": Property("name", b"disp0\x00"),
        "device_type": Property("device_type", b"display-subsystem\x00"),
        "compatible": Property("compatible", b"ravyn,pi5-display\x00"),
    }
    dt.children.setdefault("/device-tree/arm-io", []).append(disp_path)
    dt.children[disp_path] = []

    dt_blob = dt.serialize()
    (WORK / "vma2_pi5.dt").write_bytes(dt_blob)

    # 3. Build macOS 27 boot_args (4 KiB)
    ba = bytearray(0x1000)
    struct.pack_into("<HH", ba, 0, 2, 2)
    struct.pack_into("<QQQQ", ba, 8, VIRT_BASE, PHYS_BASE, managed_mem, top_kd)
    # Pre-populate 1024x768x32 fallback RAM framebuffer (display_bcm2712 upgrades to live VideoCore HDMI FB if plugged in)
    struct.pack_into("<6Q", ba, 40, fb_fallback_pa, 1, fb_stride, fb_width, fb_height, 32)
    dt_va = VIRT_BASE + (DT_PA - PHYS_BASE)
    struct.pack_into("<Q", ba, 0x60, dt_va)
    struct.pack_into("<I", ba, 0x68, len(dt_blob))
    parts = ["debug=0x14e", "serial=3", "-v", "-noprogressonce", "keepsyms=1", "-vm_compressor_wk_sw"]
    if args.cpus != 4:
        parts.append(f"cpus={args.cpus}")
    if args.extra_args:
        parts.append(args.extra_args.strip())
    if args.root_dev and args.root_dev != "system":
        parts.append(f"rd={args.root_dev}")
    elif rd_sz:
        parts.append("rd=disk1s1 -s")
    cmdline = " ".join(parts).encode()
    # boot_args.CommandLine is char[BOOT_LINE_LENGTH=1024] at 0x6c; 0x470 onward are later fields.
    if len(cmdline) > 1023:
        raise SystemExit(f"boot-args are {len(cmdline)} bytes; XNU's CommandLine holds at most 1023 + NUL")
    ba[0x6c:0x6c + len(cmdline)] = cmdline
    struct.pack_into("<Q", ba, 0x470, 0)
    struct.pack_into("<Q", ba, 0x478, managed_mem)

    # 4. Pack Stage-1 ARM64 Linux Image header + payloads into kernel_2712.img
    stage1_sz = 0x2000
    el2_off = stage1_sz
    tc_off  = el2_off + align64(len(el2_blob))
    dt_off  = tc_off  + align64(len(tc_blob))
    ba_off  = dt_off  + align64(len(dt_blob))
    kc_off  = ba_off  + align64(len(ba))
    total_sz = kc_off + align64(len(kc_blob))
    assert STAGE_ADDR + total_sz < MBOX_BUF_PA, f"Image overlaps MBOX_BUF_PA: {hex(STAGE_ADDR + total_sz)}"

    asm = f"""
.section .text.boot, "ax"
.global _start
_start:
    b       real_start
    .word   0
    .quad   0x80000
    .quad   {hex(total_sz)}
    .quad   0x0a
    .quad   0, 0, 0
    .ascii  "ARM\\x64"
    .word   0

real_start:
    msr     daifset, #0xf
    ldr     x20, ={hex(uart_pa)}
    adr     x0, msg_banner
    bl      puts

    /* Copy vma2_el2_pi5.bin -> {hex(EL2_PA)} */
    adr     x10, _start
    ldr     x11, ={hex(el2_off)}
    add     x0, x10, x11
    ldr     x1, ={hex(EL2_PA)}
    ldr     x2, ={hex(align64(len(el2_blob)))}
    bl      copy64

    /* Copy TrustCache -> {hex(TC_PA)} */
    adr     x10, _start
    ldr     x11, ={hex(tc_off)}
    add     x0, x10, x11
    ldr     x1, ={hex(TC_PA)}
    ldr     x2, ={hex(align64(len(tc_blob)))}
    bl      copy64

    /* Copy DeviceTree -> {hex(DT_PA)} */
    adr     x10, _start
    ldr     x11, ={hex(dt_off)}
    add     x0, x10, x11
    ldr     x1, ={hex(DT_PA)}
    ldr     x2, ={hex(align64(len(dt_blob)))}
    bl      copy64

    /* Copy boot_args -> {hex(BA_PA)} */
    adr     x10, _start
    ldr     x11, ={hex(ba_off)}
    add     x0, x10, x11
    ldr     x1, ={hex(BA_PA)}
    ldr     x2, ={hex(align64(len(ba)))}
    bl      copy64

    /* Copy vma2_arm64_e.img (81.67 MB) -> {hex(KC_PA)} */
    adr     x0, msg_copy_kc
    bl      puts
    adr     x10, _start
    ldr     x11, ={hex(kc_off)}
    add     x0, x10, x11
    ldr     x1, ={hex(KC_PA)}
    ldr     x2, ={hex(align64(len(kc_blob)))}
    bl      copy64

    /* Optional: copy 358 MiB initramfs -> {hex(RD_PA)} */
    ldr     x2, ={hex(align64(rd_sz))}
    cbz     x2, skip_rd
    adr     x0, msg_copy_rd
    bl      puts
    ldr     x0, ={hex(INITRD_STAGE_PA)}
    ldr     x1, ={hex(RD_PA)}
    ldr     x2, ={hex(align64(rd_sz))}  /* puts clobbers x2 */
    bl      copy64
skip_rd:

    /* Query Pi 5 VideoCore Property Mailbox for real 1024x768x32 HDMI framebuffer */
    ldr     x21, ={hex(MBOX_BUF_PA)}
    adr     x22, mbox_req
    mov     x23, #0
mbox_cp:
    ldr     w0, [x22, x23]
    str     w0, [x21, x23]
    add     x23, x23, #4
    cmp     x23, #144
    b.lo    mbox_cp
    dc      civac, x21
    add     x0, x21, #64
    dc      civac, x0
    add     x0, x21, #128
    dc      civac, x0
    dsb     sy

    ldr     x24, ={hex(VC_MBOX_PA)}
    mov     w25, #0x40000
mbox_wait_tx:
    ldr     w0, [x24, #0x18]
    tbz     w0, #31, mbox_send
    subs    w25, w25, #1
    b.ne    mbox_wait_tx
    b       mbox_done
mbox_send:
    orr     w0, w21, #8
    str     w0, [x24, #0x20]
    dsb     sy

    mov     w25, #0x100000
mbox_wait_rx:
    ldr     w0, [x24, #0x18]
    tbnz    w0, #30, mbox_rx_spin
    ldr     w1, [x24, #0x00]
    and     w2, w1, #0xf
    cmp     w2, #8
    b.eq    mbox_got_rx
mbox_rx_spin:
    subs    w25, w25, #1
    b.ne    mbox_wait_rx
    b       mbox_done
mbox_got_rx:
    dc      ivac, x21
    add     x0, x21, #64
    dc      ivac, x0
    add     x0, x21, #128
    dc      ivac, x0
    dsb     sy
    ldr     w0, [x21, #4]
    ldr     w1, =0x80000000
    cmp     w0, w1
    b.ne    mbox_done
    ldr     w26, [x21, #112]
    and     w26, w26, #0x3fffffff
    ldr     w27, [x21, #132]
    cbz     w26, mbox_done
    /* Patch boot_args.Video at {hex(BA_PA)} + 40 */
    ldr     x1, ={hex(BA_PA)}
    uxtw    x2, w26
    str     x2, [x1, #40]
    mov     x2, #1
    str     x2, [x1, #48]
    uxtw    x2, w27
    str     x2, [x1, #56]
    mov     x2, #1024
    str     x2, [x1, #64]
    mov     x2, #768
    str     x2, [x1, #72]
    mov     x2, #32
    str     x2, [x1, #80]
    adr     x0, msg_fb_ok
    bl      puts
mbox_done:

    /* Clean D-cache to PoC over EL2 stub + kernel + DT + boot_args */
    adr     x0, msg_jump
    bl      puts
    ldr     x0, ={hex(EL2_PA)}
    ldr     x1, ={hex(EL2_PA + 0x10000)}
fl_el2:
    dc      cvac, x0
    add     x0, x0, #64
    cmp     x0, x1
    b.lo    fl_el2

    ldr     x0, ={hex(PHYS_BASE)}
    ldr     x1, ={hex(top_kd)}
fl_kc:
    dc      cvac, x0
    add     x0, x0, #64
    cmp     x0, x1
    b.lo    fl_kc
    dsb     sy
    ic      iallu
    dsb     sy
    isb

    /* Jump into vma2_el2_pi5.bin at EL2! */
    ldr     x1, ={hex(EL2_PA)}
    br      x1

copy64:
    cbz     x2, copy_done
copy_loop:
    ldp     x3, x4, [x0], #16
    ldp     x5, x6, [x0], #16
    stp     x3, x4, [x1], #16
    stp     x5, x6, [x1], #16
    ldp     x3, x4, [x0], #16
    ldp     x5, x6, [x0], #16
    stp     x3, x4, [x1], #16
    stp     x5, x6, [x1], #16
    subs    x2, x2, #64
    b.hi    copy_loop
copy_done:
    ret

puts:
    ldrb    w1, [x0], #1
    cbz     w1, 2f
1:  ldr     w2, [x20, #0x18]
    tbnz    w2, #5, 1b
    str     w1, [x20, #0x00]
    b       puts
2:  ret

.balign 16
mbox_req:
    .word 144, 0
    .word 0x00048003, 8, 8, 1024, 768
    .word 0x00048004, 8, 8, 1024, 768
    .word 0x00048009, 8, 8, 0, 0
    .word 0x00048005, 4, 4, 32
    .word 0x00048006, 4, 4, 0
    .word 0x00040001, 8, 4, 4096, 0
    .word 0x00040008, 4, 4, 0
    .word 0, 0

msg_banner:  .asciz "\\r\\n[PI5-SILICON-M27] Stage-1 Relocator Online on BCM2712!\\r\\n"
msg_copy_kc: .asciz "[PI5-SILICON-M27] Relocating Apple macOS 27.2.1 (26B131) vma2 (81.67 MB) -> 0x43004000...\\r\\n"
msg_copy_rd: .asciz "[PI5-SILICON-M27] Relocating APFS Restore RAMDisk (358 MiB) -> 0x48400000...\\r\\n"
msg_fb_ok:   .asciz "[PI5-SILICON-M27] VideoCore HDMI 1024x768x32 Framebuffer Active!\\r\\n"
msg_jump:    .asciz "[PI5-SILICON-M27] Flushing caches & jumping to Pure-EL1 EL2 Stub @ 0x40080000...\\r\\n"
"""

    with tempfile.TemporaryDirectory() as td:
        s_file = Path(td) / "stage1.S"
        elf_file = Path(td) / "stage1.elf"
        bin_file = Path(td) / "stage1.bin"
        s_file.write_text(asm)
        ld_s1 = Path(td) / "s1.ld"
        ld_s1.write_text("ENTRY(_start) SECTIONS { . = 0x80000; .text : { *(.text.boot) *(.text*) *(.rodata*) } }")
        subprocess.run([
            "aarch64-linux-gnu-gcc", "-ffreestanding", "-nostdlib",
            "-Wl,-T," + str(ld_s1), str(s_file), "-o", str(elf_file)
        ], check=True)
        subprocess.run(["aarch64-linux-gnu-objcopy", "-O", "binary", str(elf_file), str(bin_file)], check=True)
        stage1_blob = bin_file.read_bytes()
        assert len(stage1_blob) <= stage1_sz, f"stage1 too large: {len(stage1_blob)}"

    out = bytearray(total_sz)
    out[0:len(stage1_blob)] = stage1_blob
    out[el2_off:el2_off + len(el2_blob)] = el2_blob
    out[tc_off:tc_off + len(tc_blob)] = tc_blob
    out[dt_off:dt_off + len(dt_blob)] = dt_blob
    out[ba_off:ba_off + len(ba)] = ba
    out[kc_off:kc_off + len(kc_blob)] = kc_blob
    args.out.write_bytes(out)
    print(f"[PI5-M27] Packed {args.out} ({len(out) / (1024*1024):.2f} MiB) | MEM={mem_size >> 30} GiB | RD={rd_sz >> 20} MiB")

    if args.deploy_tftp:
        tftp = Path(os.environ.get("MALUM_TFTP_DIR", "build/tftp"))
        bak = tftp / "kernel_2712.bigsur.img"
        if not bak.exists() and (tftp / "kernel_2712.img").exists():
            shutil.copy2(tftp / "kernel_2712.img", bak)
            print(f"[BACKUP] Saved Big Sur kernel -> {bak}")
        cfg_bak = tftp / "config.bigsur.txt"
        if not cfg_bak.exists() and (tftp / "config.txt").exists():
            shutil.copy2(tftp / "config.txt", cfg_bak)
            print(f"[BACKUP] Saved Big Sur config -> {cfg_bak}")
        shutil.copy2(args.out, tftp / "kernel_2712.img")
        print(f"[DEPLOY] Deployed macOS 27.2.1 -> {tftp / 'kernel_2712.img'}")

if __name__ == "__main__":
    main()
