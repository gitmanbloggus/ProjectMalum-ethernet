#!/usr/bin/env python3
"""Builds the Universal (arm64 + arm64e USERLAND24) RavynV3DMetal.bundle Metal plugin."""
import glob
import os
import hashlib
import shutil
import struct
import subprocess
from pathlib import Path

SRC_M = Path(__file__).resolve().parent / "MalumV3DMetal.m"
SCRATCH = Path(os.environ.get("MALUM_OUT_DIR", "build/malum-metal"))
WORK = Path("/tmp/m27_metal_v3")
INC = WORK / "inc"
TBD = WORK / "tbd"
BUNDLE = SCRATCH / "RavynV3DMetal.bundle"
# Debian/Pi OS ship ld64.lld only under /usr/lib/llvm-N/bin
LD64 = shutil.which("ld64.lld") or next(iter(sorted(glob.glob("/usr/lib/llvm-*/bin/ld64.lld"), reverse=True)), "ld64.lld")
INFO_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleExecutable</key>
    <string>RavynV3DMetal</string>
    <key>CFBundleIdentifier</key>
    <string>com.ravynos.RavynV3DMetal</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>RavynV3DMetal</string>
    <key>CFBundlePackageType</key>
    <string>BNDL</string>
    <key>CFBundleShortVersionString</key>
    <string>2.0</string>
    <key>CFBundleVersion</key>
    <string>27</string>
    <key>NSPrincipalClass</key>
    <string>RavynV3DMTLDevice</string>
</dict>
</plist>
"""

MATH_H = """#pragma once
static inline float fabsf(float x) { return __builtin_fabsf(x); }
static inline float sqrtf(float x) { return __builtin_sqrtf(x); }
static inline float fminf(float a, float b) { return a < b ? a : b; }
static inline float fmaxf(float a, float b) { return a > b ? a : b; }
"""

TBDS = {
    "libSystem.B.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/usr/lib/libSystem.B.dylib'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _malloc
      - _calloc
      - _realloc
      - _free
      - _memcpy
      - _memset
      - _strcmp
      - _strncmp
      - _strlen
      - _getenv
      - _getprogname
      - _mach_task_self_
      - _os_log_type_enabled
      - __os_log_default
      - __os_log_impl
      - _snprintf
      - _vsnprintf
      - _read
      - _poll
      - _fcntl
      - ___error
      - _clock_gettime_nsec_np
      - _os_unfair_lock_lock
      - _os_unfair_lock_unlock
      - _mmap
      - _munmap
      - _open
      - _write
      - _close
      - _getpid
      - _mkdir
      - _chmod
      - _fchmod
      - _sigaction
      - _dladdr
      - ___stack_chk_fail
      - ___stack_chk_guard
      - __NSConcreteGlobalBlock
      - __NSConcreteStackBlock
      - _bzero
...
""",
    "libobjc.A.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/usr/lib/libobjc.A.dylib'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _objc_msgSend
      - _objc_msgSendSuper2
      - _objc_getClass
      - _class_getInstanceMethod
      - _method_setImplementation
      - _objc_alloc
      - _objc_alloc_init
      - _objc_retain
      - _objc_release
      - _objc_autorelease
      - _objc_autoreleaseReturnValue
      - _objc_retainAutoreleasedReturnValue
      - _objc_storeStrong
      - _protocol_getName
      - _sel_getName
      - _sel_registerName
      - _object_getClassName
      - __objc_empty_cache
    objc-classes:
      - NSObject
...
""",
    "CoreFoundation.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _CFRetain
      - _CFRelease
...
""",
    "Foundation.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _NSLog
    objc-classes:
      - NSString
      - NSArray
      - NSDictionary
      - NSError
      - NSMethodSignature
      - NSInvocation
...
""",
    "IOKit.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _IOServiceOpen
      - _IOServiceClose
      - _IOConnectCallMethod
      - _IOConnectCallScalarMethod
      - _IOConnectCallStructMethod
      - _IOConnectMapMemory64
      - _IOConnectUnmapMemory64
      - _IORegistryEntryGetRegistryEntryID
      - _IOObjectRetain
      - _IOObjectRelease
...
""",
    "IOSurface.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/System/Library/Frameworks/IOSurface.framework/Versions/A/IOSurface'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    symbols:
      - _IOSurfaceGetID
      - _IOSurfaceGetSeed
      - _IOSurfaceLock
      - _IOSurfaceUnlock
      - _IOSurfaceGetBaseAddress
      - _IOSurfaceGetWidth
      - _IOSurfaceGetHeight
      - _IOSurfaceGetBytesPerRow
      - _IOSurfaceGetAllocSize
      - _IOSurfaceGetPlaneCount
      - _IOSurfaceGetBaseAddressOfPlane
      - _IOSurfaceGetWidthOfPlane
      - _IOSurfaceGetHeightOfPlane
      - _IOSurfaceGetBytesPerRowOfPlane
...
""",
    "Metal.tbd": """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos, arm64e-macos ]
install-name: '/System/Library/Frameworks/Metal.framework/Versions/A/Metal'
exports:
  - targets: [ arm64-macos, arm64e-macos ]
    objc-classes:
      - _MTLDevice
      - _MTLObjectWithLabel
      - MTLTextureDescriptor
...
""",
}


def compute_cdhash(macho_bytes: bytes) -> bytes:
    ncmds = struct.unpack_from("<I", macho_bytes, 16)[0]
    off = 32
    cs_off = cs_sz = 0
    for _ in range(ncmds):
        cmd, cmdsz = struct.unpack_from("<II", macho_bytes, off)
        if cmd == 0x1D:
            cs_off, cs_sz = struct.unpack_from("<II", macho_bytes, off + 8)
            break
        off += cmdsz
    assert cs_off and cs_sz
    sb_magic, _sb_len, sb_cnt = struct.unpack_from(">III", macho_bytes, cs_off)
    assert sb_magic == 0xFADE0CC0
    for i in range(sb_cnt):
        _bt, boff = struct.unpack_from(">II", macho_bytes, cs_off + 12 + i * 8)
        cd = cs_off + boff
        cd_magic, cd_len = struct.unpack_from(">II", macho_bytes, cd)
        if cd_magic == 0xFADE0C02:
            return hashlib.sha256(macho_bytes[cd : cd + cd_len]).digest()[:20]
    raise RuntimeError("No CodeDirectory found")


def convert_arm64_to_arm64e_chained(src_arm64: Path, dst_arm64e: Path) -> None:
    b = bytearray(src_arm64.read_bytes())
    struct.pack_into("<I", b, 8, 0x80000002)
    ncmds = struct.unpack_from("<I", b, 16)[0]
    off = 32
    cf_off = cf_sz = cs_off = cs_sz = 0
    for _ in range(ncmds):
        cmd, cmdsz = struct.unpack_from("<II", b, off)
        if cmd == 0x80000034:
            cf_off, cf_sz = struct.unpack_from("<II", b, off + 8)
        elif cmd == 0x1D:
            cs_off, cs_sz = struct.unpack_from("<II", b, off + 8)
        off += cmdsz
    assert cf_off and cf_sz and cs_off and cs_sz
    _ver, starts_off, _imp_off, _sym_off, _imp_cnt, _imp_fmt, _sym_fmt = struct.unpack_from("<7I", b, cf_off)
    scnt = struct.unpack_from("<I", b, cf_off + starts_off)[0]
    total_binds = total_rebases = 0
    for si in range(scnt):
        so = struct.unpack_from("<I", b, cf_off + starts_off + 4 + si * 4)[0]
        if not so:
            continue
        base = cf_off + starts_off + so
        _s_sz, pg_sz, ptr_fmt, seg_off, _max_valid, pg_cnt = struct.unpack_from("<IHHIQH", b, base)
        assert ptr_fmt == 2, f"Expected ptr_fmt 2, got {ptr_fmt}"
        struct.pack_into("<H", b, base + 6, 12)
        for pi in range(pg_cnt):
            po = struct.unpack_from("<H", b, base + 22 + pi * 2)[0]
            if po == 0xFFFF:
                continue
            cur = seg_off + pi * pg_sz + po
            while True:
                assert (cur & 7) == 0, f"Unaligned chained ptr at {cur:#x}"
                val = struct.unpack_from("<Q", b, cur)[0]
                nxt4 = (val >> 51) & 0xFFF
                assert (nxt4 & 1) == 0, f"Odd stride {nxt4} at {cur:#x}"
                nxt8 = nxt4 >> 1
                assert nxt8 < 2048
                is_bind = (val >> 63) & 1
                if is_bind:
                    ordinal = val & 0xFFFFFF
                    addend = (val >> 24) & 0xFF
                    if addend & 0x80:
                        addend -= 256
                    new_val = (ordinal & 0xFFFFFF) | ((addend & 0x7FFFF) << 32) | (nxt8 << 51) | (1 << 62)
                    total_binds += 1
                else:
                    target = val & ((1 << 36) - 1)
                    high8 = (val >> 36) & 0xFF
                    new_val = (target & ((1 << 43) - 1)) | (high8 << 43) | (nxt8 << 51)
                    total_rebases += 1
                struct.pack_into("<Q", b, cur, new_val)
                if nxt4 == 0:
                    break
                cur += nxt4 * 4
    sb_magic, _sb_len, sb_cnt = struct.unpack_from(">III", b, cs_off)
    assert sb_magic == 0xFADE0CC0
    resigned = False
    for i in range(sb_cnt):
        _bt, boff = struct.unpack_from(">II", b, cs_off + 12 + i * 8)
        cd = cs_off + boff
        cd_magic, _cd_len, _v, _fl, hash_off, _id_off, _nspec, n_code, code_lim, hsz, htype, _pl, pshift = (
            struct.unpack_from(">IIIIIIIIIBBBB", b, cd)
        )
        if cd_magic == 0xFADE0C02:
            assert htype == 2 and hsz == 32
            pg_sz = 1 << pshift
            for pg in range(n_code):
                start = pg * pg_sz
                end = min(start + pg_sz, code_lim)
                b[cd + hash_off + pg * 32 : cd + hash_off + (pg + 1) * 32] = hashlib.sha256(bytes(b[start:end])).digest()
            resigned = True
            break
    assert resigned
    dst_arm64e.write_bytes(b)
    print(f"[METAL] Converted arm64 -> arm64e USERLAND24: {total_binds} binds, {total_rebases} rebases, {n_code} pages")


def make_universal(arm64_path: Path, arm64e_path: Path, out_path: Path) -> None:
    s1 = arm64_path.read_bytes()
    s2 = arm64e_path.read_bytes()
    align = 16384
    off1 = align
    off2 = (off1 + len(s1) + align - 1) & ~(align - 1)
    hdr = bytearray(off2 + len(s2))
    struct.pack_into(">II", hdr, 0, 0xCAFEBABE, 2)
    struct.pack_into(">IIIII", hdr, 8,  0x0100000C, 0x00000000, off1, len(s1), 14)
    struct.pack_into(">IIIII", hdr, 28, 0x0100000C, 0x80000002, off2, len(s2), 14)
    hdr[off1 : off1 + len(s1)] = s1
    hdr[off2 : off2 + len(s2)] = s2
    out_path.write_bytes(hdr)


def main() -> None:
    INC.mkdir(parents=True, exist_ok=True)
    TBD.mkdir(parents=True, exist_ok=True)
    (INC / "math.h").write_text(MATH_H)
    (INC / "string.h").write_text("""#pragma once
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int strcmp(const char *a, const char *b);
size_t strlen(const char *s);
""")
    (INC / "stdio.h").write_text("#pragma once\n")
    for name, body in TBDS.items():
        (TBD / name).write_text(body)

    res_dir = subprocess.check_output(["clang", "-print-resource-dir"], text=True).strip()
    res_inc = f"{res_dir}/include"

    src = SRC_M.read_text()
    old_guard = 'if (prog && strcmp(prog, "WindowServer") == 0 && !getenv("RAVYN_METAL_WS")) {'
    new_guard = 'if (prog && strcmp(prog, "WindowServer") == 0 && getenv("RAVYN_NO_METAL_WS")) {'
    if old_guard in src:
        src = src.replace(old_guard, new_guard, 1)
    patched_m = WORK / "RavynV3DMetal_m27.m"
    patched_m.write_text(src)

    obj = WORK / "RavynV3DMetal.arm64.o"
    arm64_bin = WORK / "RavynV3DMetal.arm64"
    arm64e_bin = WORK / "RavynV3DMetal.arm64e"

    subprocess.run([
        "clang", "-target", "arm64-apple-macos15.0", "-x", "objective-c",
        "-nostdinc", "-I", str(INC), "-I", str(SRC_M.parent), "-isystem", res_inc,
        "-O2", "-fno-stack-protector", "-fno-builtin",
        "-fobjc-runtime=macosx-15.0", "-fno-objc-arc",
        "-c", str(patched_m), "-o", str(obj),
    ], check=True)
    subprocess.run([
        LD64, "-arch", "arm64", "-platform_version", "macos", "15.0", "15.0",
        "-fixup_chains", "-bundle", "-adhoc_codesign",
        str(obj),
        str(TBD / "libSystem.B.tbd"),
        str(TBD / "libobjc.A.tbd"),
        str(TBD / "CoreFoundation.tbd"),
        str(TBD / "Foundation.tbd"),
        str(TBD / "IOKit.tbd"),
        str(TBD / "IOSurface.tbd"),
        str(TBD / "Metal.tbd"),
        "-o", str(arm64_bin),
    ], check=True)

    convert_arm64_to_arm64e_chained(arm64_bin, arm64e_bin)
    cd_arm64 = compute_cdhash(arm64_bin.read_bytes()).hex()
    cd_arm64e = compute_cdhash(arm64e_bin.read_bytes()).hex()

    if BUNDLE.exists():
        shutil.rmtree(BUNDLE)
    (BUNDLE / "Contents/MacOS").mkdir(parents=True)
    (BUNDLE / "Contents/Info.plist").write_text(INFO_PLIST)
    binary = BUNDLE / "Contents/MacOS/RavynV3DMetal"
    make_universal(arm64_bin, arm64e_bin, binary)
    binary.chmod(0o755)

    print(f"BUNDLE={BUNDLE}")
    print(f"BINARY_SHA256={hashlib.sha256(binary.read_bytes()).hexdigest()}")
    print(f"CDHASH_ARM64={cd_arm64}")
    print(f"CDHASH_ARM64E={cd_arm64e}")


if __name__ == "__main__":
    main()
