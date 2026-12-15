#!/usr/bin/env python3
"""Extract the vma2 (VirtualMac2,1) boot inputs from a local macOS 27.2.1 (26B131) IPSW.

Writes the kernelcache Mach-O and DeviceTree to the downloads directory, the kernelcache again as
WORK/vma2_raw.img (the malum_xlate.py input), and the vma2 TrustCaches to the rootfs directory.
With --ramdisk it writes the restore ramdisk as WORK/ramdisk_gpt.raw (GPT + APFS, the
malum_pack.py --with-ramdisk input). With --images it also extracts the vma2 OS, Cryptex and
ramdisk images, and with --decrypt it decrypts any .aea image through fetch_macos27_rootfs.py.
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import os
import plistlib
import shutil
import struct
import sys
import tempfile
import uuid
import zipfile
import zlib
from pathlib import Path

from malum_xlate import VMA2_TEXT_EXEC_OFF, VMA2_TEXT_EXEC_SIZE, VMA2_VIRT_BASE

DOWNLOADS = Path(os.environ.get("MALUM_DOWNLOADS_DIR", "build/downloads/macos27-27.2.1-26B131"))
ROOTFS = Path(os.environ.get("MALUM_ROOTFS_DIR", "build/macos27-rootfs"))
WORK = Path(os.environ.get("MALUM_WORK_DIR", "build/work"))

VMA2_DEVICE_CLASS = "vma2macosap"
LC_SEGMENT_64 = 0x19
MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_ARM64 = 0x0100000C
LZFSE_CANDIDATES = ("/opt/homebrew/lib/liblzfse.dylib", "/usr/local/lib/liblzfse.dylib")


def find_liblzfse() -> str | None:
    """Path to a liblzfse shared library (needed by fetch_macos27_rootfs.py's AEA decoder)."""
    if os.environ.get("MALUM_LZFSE_SO"):
        return os.environ["MALUM_LZFSE_SO"]
    for path in LZFSE_CANDIDATES:
        if Path(path).is_file():
            return path
    return ctypes.util.find_library("lzfse")


def lzfse_decode(src: bytes, dst_size: int) -> bytes:
    """Decode an LZFSE stream whose decoded size is exactly dst_size."""
    lib_path = find_liblzfse()
    if lib_path:
        lib = ctypes.CDLL(lib_path)
        lib.lzfse_decode_buffer.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p
        ]
        lib.lzfse_decode_buffer.restype = ctypes.c_size_t
        decode = lib.lzfse_decode_buffer
    elif sys.platform == "darwin":
        lib = ctypes.CDLL("/usr/lib/libcompression.dylib")
        lib.compression_decode_buffer.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_int
        ]
        lib.compression_decode_buffer.restype = ctypes.c_size_t

        def decode(d, dn, s, sn, scratch):  # COMPRESSION_LZFSE = 0x801
            return lib.compression_decode_buffer(d, dn, s, sn, scratch, 0x801)
    else:
        raise RuntimeError("liblzfse not found: install liblzfse1 (Debian) or set MALUM_LZFSE_SO")

    # One spare byte so an over-long stream shows up as a size mismatch instead of truncation.
    dst = ctypes.create_string_buffer(dst_size + 1)
    n = decode(dst, dst_size + 1, src, len(src), None)
    if n != dst_size:
        raise RuntimeError(f"LZFSE decode produced {n} bytes, expected {dst_size}")
    return dst.raw[:dst_size]


def der_element(buf: bytes, pos: int, end: int) -> tuple[int, int, int]:
    """Return (tag, content_start, content_end) of the DER element at pos."""
    if pos + 2 > end:
        raise ValueError("truncated DER element")
    tag, first = buf[pos], buf[pos + 1]
    pos += 2
    if first < 0x80:
        length = first
    else:
        nbytes = first & 0x7F
        if nbytes == 0 or nbytes > 8 or pos + nbytes > end:
            raise ValueError("invalid DER length")
        length = int.from_bytes(buf[pos : pos + nbytes], "big")
        pos += nbytes
    if pos + length > end:
        raise ValueError("DER element exceeds its container")
    return tag, pos, pos + length


def unwrap_im4p(data: bytes) -> bytes:
    """Return the decoded payload of an unencrypted IM4P (raw or LZFSE with size info)."""
    tag, pos, end = der_element(data, 0, len(data))
    if tag != 0x30:
        raise ValueError("not an IM4P: outer element is not a SEQUENCE")
    items = []
    while pos < end:
        t, s, e = der_element(data, pos, end)
        items.append((t, s, e))
        pos = e
    if len(items) < 4 or data[items[0][1] : items[0][2]] != b"IM4P" or items[3][0] != 0x04:
        raise ValueError("not an IM4P: missing magic or payload")
    payload = data[items[3][1] : items[3][2]]

    decoded_size = None
    for t, s, e in items[4:]:
        if t == 0x04:
            raise ValueError("IM4P payload is encrypted (keybag present)")
        if t == 0x30:
            ints = []
            p = s
            while p < e:
                it, is_, ie = der_element(data, p, e)
                if it != 0x02:
                    raise ValueError("unexpected IM4P compression info")
                ints.append(int.from_bytes(data[is_:ie], "big"))
                p = ie
            if len(ints) != 2 or ints[0] != 1:
                raise ValueError(f"unsupported IM4P compression info {ints}")
            decoded_size = ints[1]

    if payload[:3] == b"bvx":
        if decoded_size is None:
            raise ValueError("LZFSE IM4P payload has no decoded size")
        return lzfse_decode(payload, decoded_size)
    if payload[:8] == b"complzss":
        raise ValueError("LZSS-compressed IM4P payloads are not supported")
    return payload


def check_flat_layout(macho: bytes) -> list[tuple[str, int, int, int]]:
    """Require the file layout the xlate/inject/pack tools assume: fileoff == vmaddr - VMA2_VIRT_BASE
    for every file-backed segment, and __TEXT_EXEC exactly where malum_xlate.py expects it."""
    if len(macho) < 32:
        raise ValueError("kernelcache too small to be a Mach-O")
    magic, cputype, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", macho, 0)
    if magic != MH_MAGIC_64 or cputype != CPU_TYPE_ARM64:
        raise ValueError(f"not an arm64 Mach-O (magic {magic:#x}, cputype {cputype:#x})")

    segs = []
    p = 32
    for _ in range(ncmds):
        if p + 8 > len(macho):
            raise ValueError("load commands exceed file")
        cmd, size = struct.unpack_from("<2I", macho, p)
        if size < 8 or p + size > len(macho):
            raise ValueError("invalid load command size")
        if cmd == LC_SEGMENT_64:
            name, vmaddr, _, fileoff, filesize = struct.unpack_from("<16s4Q", macho, p + 8)
            segs.append((name.rstrip(b"\0").decode("latin1"), vmaddr, fileoff, filesize))
        p += size

    for name, vmaddr, fileoff, filesize in segs:
        if filesize and fileoff != vmaddr - VMA2_VIRT_BASE:
            raise ValueError(f"segment {name}: fileoff {fileoff:#x} != vmaddr {vmaddr:#x} - VMA2_VIRT_BASE")
    text_exec = [(fo, fs) for name, _, fo, fs in segs if name == "__TEXT_EXEC"]
    if text_exec != [(VMA2_TEXT_EXEC_OFF, VMA2_TEXT_EXEC_SIZE)]:
        raise ValueError(
            f"__TEXT_EXEC {text_exec} does not match malum_xlate.py "
            f"({VMA2_TEXT_EXEC_OFF:#x}, {VMA2_TEXT_EXEC_SIZE:#x}); this is not the 26B131 vma2 kernelcache"
        )
    return segs


APFS_PART_TYPE = uuid.UUID("7C3457EF-0000-11AA-AA11-00306543ECAC")
SECTOR = 512
GPT_ENTRIES = 128
GPT_ENTRY_SIZE = 128
GPT_FIRST_PART_LBA = 40  # 4 KiB aligned


def is_apfs_container(data: bytes) -> bool:
    return data[32:36] == b"NXSB"


def is_gpt_disk(data: bytes) -> bool:
    return data[SECTOR : SECTOR + 8] == b"EFI PART"


def wrap_gpt(apfs: bytes, disk_guid: uuid.UUID | None = None, part_guid: uuid.UUID | None = None) -> bytes:
    """Wrap a raw APFS container in a 512-byte-sector GPT disk with one APFS partition."""
    if not is_apfs_container(apfs):
        raise ValueError("not an APFS container (no NXSB magic)")
    part_sectors = -(-len(apfs) // SECTOR)
    table_sectors = GPT_ENTRIES * GPT_ENTRY_SIZE // SECTOR
    first, last = GPT_FIRST_PART_LBA, GPT_FIRST_PART_LBA + part_sectors - 1
    total = last + 1 + table_sectors + 1
    disk_guid = disk_guid or uuid.uuid4()
    part_guid = part_guid or uuid.uuid4()

    entries = bytearray(GPT_ENTRIES * GPT_ENTRY_SIZE)
    struct.pack_into("<16s16sQQQ72s", entries, 0, APFS_PART_TYPE.bytes_le, part_guid.bytes_le,
                     first, last, 0, "ramdisk".encode("utf-16-le"))
    entries_crc = zlib.crc32(entries)

    def header(current: int, backup: int, entries_lba: int) -> bytes:
        hdr = bytearray(struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, current, backup,
                                    2 + table_sectors, total - 2 - table_sectors,
                                    disk_guid.bytes_le, entries_lba, GPT_ENTRIES, GPT_ENTRY_SIZE, entries_crc))
        struct.pack_into("<I", hdr, 16, zlib.crc32(hdr))
        return bytes(hdr).ljust(SECTOR, b"\0")

    disk = bytearray(total * SECTOR)
    mbr_size = min(total - 1, 0xFFFFFFFF)
    struct.pack_into("<B3sB3sII", disk, 446, 0, b"\0\x02\0", 0xEE, b"\xff\xff\xff", 1, mbr_size)
    disk[510:512] = b"\x55\xaa"
    disk[SECTOR : 2 * SECTOR] = header(1, total - 1, 2)
    disk[2 * SECTOR : (2 + table_sectors) * SECTOR] = entries
    disk[first * SECTOR : first * SECTOR + len(apfs)] = apfs
    backup_entries = total - 1 - table_sectors
    disk[backup_entries * SECTOR : (total - 1) * SECTOR] = entries
    disk[(total - 1) * SECTOR :] = header(total - 1, 1, backup_entries)
    return bytes(disk)


def ramdisk_disk_image(payload: bytes, scratch: Path) -> bytes:
    """GPT disk image from a restore ramdisk payload (raw APFS, GPT disk, or UDIF .dmg)."""
    if payload[-512:-508] == b"koly":
        lib = find_liblzfse()
        if lib:
            os.environ.setdefault("MALUM_LZFSE_SO", lib)
        from dmg_to_raw import convert_dmg

        src, dst = scratch / "ramdisk.udif", scratch / "ramdisk.raw"
        src.write_bytes(payload)
        convert_dmg(src, dst)
        payload = dst.read_bytes()
    if is_gpt_disk(payload):
        return payload
    if is_apfs_container(payload):
        return wrap_gpt(payload)
    raise ValueError("restore ramdisk is neither UDIF, GPT nor raw APFS")


def vma2_manifest(manifest: dict) -> dict:
    """Return the vma2 build identity's Manifest, preferring an Erase install variant."""
    identities = [bi for bi in manifest.get("BuildIdentities", [])
                  if bi.get("Info", {}).get("DeviceClass") == VMA2_DEVICE_CLASS]
    if not identities:
        raise ValueError(f"no {VMA2_DEVICE_CLASS} build identity in BuildManifest.plist")
    erase = [bi for bi in identities if "Erase" in bi.get("Info", {}).get("Variant", "")]
    return (erase or identities)[0]["Manifest"]


def manifest_path(manifest: dict, key: str) -> str:
    path = manifest.get(key, {}).get("Info", {}).get("Path")
    if not path:
        raise ValueError(f"vma2 build identity has no {key} path")
    return path


def extract_member(ipsw: zipfile.ZipFile, member: str, dst: Path) -> Path:
    """Copy one IPSW member to dst, skipping it when dst already has the expected size."""
    size = ipsw.getinfo(member).file_size
    if dst.is_file() and dst.stat().st_size == size:
        print(f"[CACHED] {dst}", flush=True)
        return dst
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_name(dst.name + ".part")
    with ipsw.open(member) as src, tmp.open("wb") as out:
        shutil.copyfileobj(src, out, 16 * 1024 * 1024)
    os.replace(tmp, dst)
    print(f"[EXTRACTED] {member} -> {dst} ({size:,} B)", flush=True)
    return dst


def write_atomic(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(tmp, path)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("ipsw", type=Path, help="UniversalMac_27.2.1_26B131_Restore.ipsw")
    ap.add_argument("--downloads-dir", type=Path, default=DOWNLOADS)
    ap.add_argument("--rootfs-dir", type=Path, default=ROOTFS)
    ap.add_argument("--work-dir", type=Path, default=WORK)
    ap.add_argument("--ramdisk", action="store_true", help="write the restore ramdisk as WORK/ramdisk_gpt.raw")
    ap.add_argument("--images", action="store_true", help="also extract the vma2 .dmg/.dmg.aea images (~20 GB)")
    ap.add_argument("--decrypt", action="store_true", help="decrypt extracted .aea images (needs network)")
    args = ap.parse_args()

    with zipfile.ZipFile(args.ipsw) as ipsw:
        manifest = vma2_manifest(plistlib.loads(ipsw.read("BuildManifest.plist")))

        kc_im4p = extract_member(ipsw, manifest_path(manifest, "KernelCache"),
                                 args.downloads_dir / "kernelcache.release.vma2")
        kc = unwrap_im4p(kc_im4p.read_bytes())
        segs = check_flat_layout(kc)
        write_atomic(args.downloads_dir / "kernelcache.release.vma2.macho", kc)
        write_atomic(args.work_dir / "vma2_raw.img", kc)
        print(f"[KC] {len(kc):,} B Mach-O, {len(segs)} segments, __TEXT_EXEC at {VMA2_TEXT_EXEC_OFF:#x} "
              f"-> {args.work_dir / 'vma2_raw.img'}", flush=True)

        dt_member = manifest_path(manifest, "DeviceTree")
        dt_im4p = extract_member(ipsw, dt_member, args.downloads_dir / Path(dt_member).name)
        dt = unwrap_im4p(dt_im4p.read_bytes())
        dt_out = args.downloads_dir / "DeviceTree.vma2macosap.bin"
        write_atomic(dt_out, dt)
        print(f"[DT] {len(dt):,} B -> {dt_out}", flush=True)

        paths = sorted({e["Info"]["Path"] for e in manifest.values()
                        if isinstance(e, dict) and e.get("Info", {}).get("Path")})
        for p in (p for p in paths if p.endswith(".trustcache")):
            extract_member(ipsw, p, args.rootfs_dir / Path(p).name)

        if args.ramdisk:
            rd_member = manifest_path(manifest, "RestoreRamDisk")
            if rd_member.endswith(".aea"):
                sys.exit(f"restore ramdisk {rd_member} is AEA-encrypted; not supported by --ramdisk yet")
            rd_file = extract_member(ipsw, rd_member, args.rootfs_dir / Path(rd_member).name)
            raw = rd_file.read_bytes()
            payload = unwrap_im4p(raw) if raw[:1] == b"\x30" else raw
            with tempfile.TemporaryDirectory() as td:
                disk = ramdisk_disk_image(payload, Path(td))
            rd_out = args.work_dir / "ramdisk_gpt.raw"
            write_atomic(rd_out, disk)
            rd_tc = f"Firmware/{Path(rd_member).name}.trustcache"
            print(f"[RAMDISK] {rd_member} -> {rd_out} ({len(disk):,} B); its TrustCache: "
                  f"{args.rootfs_dir / Path(rd_tc).name if rd_tc in paths else 'NOT FOUND in manifest'}", flush=True)

        if args.images:
            for p in (p for p in paths if p.endswith((".dmg", ".dmg.aea"))):
                extract_member(ipsw, p, args.rootfs_dir / Path(p).name)

    if args.decrypt:
        lib = find_liblzfse()
        if not lib:
            sys.exit("--decrypt needs liblzfse: `brew install lzfse` (macOS) or `apt install liblzfse1`")
        os.environ["MALUM_LZFSE_SO"] = lib
        from fetch_macos27_rootfs import decrypt_aea_file

        for aea in sorted(args.rootfs_dir.glob("*.dmg.aea")):
            decrypt_aea_file(aea, aea.with_suffix(""))


if __name__ == "__main__":
    main()
