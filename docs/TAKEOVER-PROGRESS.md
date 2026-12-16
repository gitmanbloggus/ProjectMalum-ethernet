# Install-chain takeover progress (2026-12-13)

Running log of the work that follows `docs/INSTALL-TRACE.md`. It started as
host-only verification but now covers the whole chain up to physical hardware:
host tooling and tests, QEMU harnesses (RAMDisk single-user, PCIe OS-disk and
PCIe disk-root boots), and a real Pi 5 with a provisioned 256 GB card that
boots BaseSystem single-user and reaches `libignition` on the OS root.

Entries are chronological. Later sections supersede earlier conclusions where
they conflict; anything marked as a hypothesis is not verified. For the
consolidated, evidence-classed status see `ROADMAP.md` (Track A).

## Environment

- Host: x86_64 Arch Linux. Host `sudo` is interactive-only, so no host packages
  were installed.
- All tooling runs in Distrobox `malum-check` (Debian 13 trixie,
  `docker.io/library/debian:latest`): `clang` 19.1.7, `lld`/`llvm` 19,
  `gcc-aarch64-linux-gnu` 14.2.0, `git` 2.47.3, `python3` 3.13.5, plus
  `lzfse` 1.0 (see below). Passwordless `sudo` works *inside* the box.
- Repo remotes: `origin` = upstream `Cam396/ProjectMalum`,
  `fork` = `gitmanbloggus/ProjectMalum`.
- `./scripts/check.sh` PASSED at `a927bb6` and at `15ace7e`
  (18 Python tests, audit, EL2 builds, synthetic-KPI kext compile;
  `ruff` and `malum-air2v3d` stages SKIP locally as before).

## Apple inputs obtained

`malum-xlate/probe_macos27_ipsw.py` range-fetches selected members of
`UniversalMac_27.2.1_26B131_Restore.ipsw` from Apple's CDN (not the full
24 GiB file) into `build/downloads/macos27-27.2.1-26B131/` (gitignored):

- `SystemVersion.plist`: `ProductUserVisibleVersion 27.2.1`, build `26B131` — confirmed.
- `DeviceTree.vma2macosap.im4p`: 6,587 B; `kernelcache.release.vma2`: 23,221,549 B.
- `BuildIdentities`: `vma2macosap -> kernelcache.release.vma2`, `SPTM=None`, `TXM=None`.

## IM4P unwrap + LZFSE decode (answers TRACE Q2/Q3)

The extracted members are DER `SEQUENCE` IMG4 containers:
`IM4P`, type (`krnl`/`dtre`), description string, `OCTET STRING` payload
(starts `bvx2`, LZFSE), then a compression-info `SEQUENCE` of INTEGERs whose
second value is the uncompressed size, plus an optional IM4M element.

- Kernelcache: payload 23,221,293 B, header uncompressed size **81,674,240**.
- vma2 DeviceTree: payload 6,525 B, header uncompressed size **61,212**.
- `lzfse -decode` (Debian `lzfse` package in the Distrobox) reproduced both
  sizes exactly: `kernelcache.release.vma2.macho` (81,674,240 B) and
  `DeviceTree.vma2macosap.bin` (61,212 B).

Note: the DER payload extraction used for this investigation was originally
done ad hoc; it is now implemented as `malum-xlate/ipsw_unwrap.py`
(strict DER IM4P parsing + `liblzfse` decode, with tests), and reproduces
both binaries byte-identically.

## Section 3 solved: `vma2_raw.img` is the `.macho` file

Mach-O segment table of the decompressed kernelcache vs
`malum-xlate/malum_xlate.py` constants:

- `__TEXT` vmaddr `0xfffffe0007004000` == `VMA2_VIRT_BASE`
- `__TEXT_EXEC` fileoff `0xf94000`, filesize `0x28d0000` ==
  `TEXT_EXEC_OFF` / `TEXT_EXEC_SIZE` exactly

So the missing producer is: range-extract IM4P -> DER payload ->
`lzfse -decode` -> copy `.macho` to `build/work/vma2_raw.img`.

## Chain steps verified on the real kernelcache

- **Section 4A translate (works):** `malum_xlate.py` on the real image:
  538,707 instructions rewritten in 2.76 s (RET=83,768, BR=38,127,
  BLR=171,395, NOP=245,360, PACGA=17, SB/TLBI/SYS=40, FIPS=3, FairPlay=1),
  output `build/work/vma2_arm64.img`.
- **Section 4C EL1 shim inject (works):** `inject_el1_shim.py` succeeds on
  the translated image (shim 5,311 B at `0xfffffe0008d80000`), output
  `build/work/vma2_arm64_e.img`.
- **Section 4B KPI generation (FIXED, see below).**
- **Section 4D real kext build (works):** built and injected into a copy of
  the shimmed image; hook `0xfffffe000a474e8c -> 0xfffffe0008da08f0`.

## Section 4B break and fix: chained-fixup vtable entries

`malum-kext/gen_vma2_kpi.py` fails on the real kernelcache:

```
RuntimeError: Could not find vtable slot matching '12getMetaClassEv'
```

Root cause: `vtable_slots()` reads raw `uint64` file entries as plain VAs,
but in this kernelcache the `__DATA_CONST` vtable pointers are dyld
chained-fixup encodings (e.g. `0x80113771036ef98c`), not VAs.
`LC_DYLD_CHAINED_FIXUPS` reports `pointer_format=8` for the `__DATA_CONST`
and `__DATA` segments. Empirically, for `__ZTV9IOService` slots,
`VIRT_BASE + (raw & 0xFFFFFFFF)` lands exactly on an `llvm-nm` symbol for
199/200 slots (the 36-bit mask does not work; bits 32+ are chain metadata).

Fixed in `malum-kext/gen_vma2_kpi.py`: parse `LC_DYLD_CHAINED_FIXUPS`
starts per segment and decode in `vtable_slots()` — format 8
(`DYLD_CHAINED_PTR_64_KERNEL_CACHE`, layout `target:30, cacheLevel:2,
diversity:16, addrDiv:1, key:2, next:12, isAuth:1` per dyld's
`mach-o/fixup-chains.h`) as `VIRT_BASE + target` with `cacheLevel != 0`
rejected explicitly; formats 1/2/6 handled per the same header, bind
pointers and unknown formats raise `RuntimeError` instead of guessing.
The synthetic-KPI path is unchanged. Two regression tests in
`tests/test_kpi_gen.py` build a minimal chained Mach-O (they failed before
the fix). Validation on the real kernelcache: generation succeeds —
`[KPI-GEN] Resolved 140 KPIs & 68 vtable slots` — and the section 4D real
build compiles and injects cleanly (see above). Python tests: 20 pass;
`./scripts/check.sh` PASSED.

## Section 2: `appledt`/`nvram` implemented

Clean-room `malum-xlate/appledt.py` and `malum-xlate/nvram.py` are now in
the repo, so the three callers import them from a bare clone (the
`MALUM_PROBES_DIR` override still takes precedence when set). Format:
node = `u32le n_properties, u32le n_children`; property =
`name[32] NUL-padded, u32le length|flags, value padded to 4 bytes`;
children follow recursively — matching the legacy serializer in
`malum-bmc/host/pack_pi5_netboot_xnu.py` and consuming the real blob
exactly (61,212/61,212 bytes, 139 nodes).

Semantics pinned against the real blob: every `set`/`set_u32` target
exists in it, while several `put` targets (`dram-base`, `nvram-proxy-data`,
memory-map `TrustCache`) are absent, so `set` replaces an existing
property (missing node/property raises `KeyError`) and `put` upserts.
`resolve_placeholders()` handles bit-31 directive properties without a
syscfg source (darwin-vm behavior): a sized directive (`syscfg/SrNm/0x20`,
`macaddr/...,syscfg/WMac/6`) becomes that many zero bytes with the flag
cleared, an unsized directive (`syscfg/Coor`) is deleted. Nodes' existing
sequential `AAPL,phandle` values (1..139) are preserved as ordinary
properties; no phandles are invented for new nodes (legacy-writer behavior).

`nvram.empty_bank()` builds CHRP partitions per XNU's IONVRAM contract
(its proxy walk requires a sane common partition): Apple header partition
(sig `0x5a`, generation 1, adler32), common partition (sig `0x70`,
`2common` for `chrp-v2`) ending at `common_end`, then a free partition
(sig `0x7f`) to `bank_size`; header checksums are folded sums as in
`chrp_checksum`. `common_end` is interpreted as the common area's end
offset; with empty (zero) common content the exact boundary is inert.

Validation: `serialize(parse(real blob))` is byte-identical (61,212 B);
`malum_pack.py` now runs end-to-end in the Distrobox and packs
`kernel_2712_macos27.img` (77.96 MiB) — with a dummy *empty* TrustCache,
so this proves the pack mechanism only, not a bootable image. Patched DT
spot-checked (103 nodes, 54 MHz root clock, dram/nvram props, `disp0`
added, cpu4+ dropped, `ARM,gicv2`). Synthetic regression tests in
`tests/test_appledt.py` (7 tests, no Apple bytes committed).

## Rootfs fetch and QEMU Restore boot

All fetch groups were range-downloaded and AEA-decrypted in the Distrobox
(`fetch_macos27_rootfs.py`, `MALUM_LZFSE_SO` pointing at the system
liblzfse): trustcaches, basesystem (1,248 MiB), appos (31 MiB), systemos
(2,304 MiB) and OS (10,752 MiB), HMAC-verified at decrypt time. Only the
basesystem DMG is UDIF (converted with `dmg_to_raw.py`); the OS, SystemOS
and AppOS payloads are already raw APFS images after decryption.

`boot_vma2_qemu.py` now boots macOS 27.2.1 on QEMU `virt` to a mounted
Restore RAMDisk root and running launchd (serial log evidence in the
working tree's `build/work/`):

- TrustCache placement follows the Pi pack layout (`TC_PA == PHYS_BASE ==
  0x42F04000`, `VIRT_BASE` slided by `-0x100000`). The old QEMU constants
  panicked in `arm_vm_init` twice: first `TrustCache region is in an
  unexpected place` (TC above segLOWEST), then `phystokv: illegal PA`
  (TC below physBase) — both messages were recovered from guest stack
  memory via the QEMU monitor, as the panics occur before serial output.
- The DT now sets `boot-ramdmg-size`/`boot-ramdmg-extents` plus
  `boot-uuid`/`apfs-preboot-uuid` (`D10C5F4D-…`, the ramdisk volume UUID),
  so XNU mounts the APFS ramdisk (`mount-complete volume ramdisk`)
  instead of the legacy `rd=md0` HFS-only path.
- The Restore RAMDisk's own TrustCache v1 (`141-12288-179.dmg.trustcache`,
  type `rtsc`, 1,058 entries) was missing from the fetch script's
  trustcaches list (now added). Without it AMFI rejects
  `/usr/lib/libSystem.B.dylib` (its CDHashes are only in that module).
  The QEMU external TrustCache is a 2-module container (merged v2 modules
  for kernel/OS/SystemOS/AppOS plus the ramdisk v1 module), emitted by
  `malum-xlate/build_trustcache.py`. XNU loads only module indices 0 and
  1, so `trustcache.build_external_tc` merges all v2 inputs into module 0
  and combines all v1 inputs into module 1; a naive one-module-per-file
  container silently loses the ramdisk v1 hashes to the index>=2 skip.
- The script now uses the shim-injected `vma2_arm64_e.img` (plain
  translated image faults on EL0 PAC in launchd; with the shim,
  `[EL1-(e) TIER1]` rewrites run), passes `-nic none` (no
  `efi-virtio.rom` in Debian's QEMU packages), and allows 120 s for TCG.
- Result: `BSD root: md0`, APFS mount-complete, `load_init_program:
  /sbin/launchd`, libignition hello, launchd bootstrapper in Restore mode
  (`Restore environment starting`, SIP engaged, boot tasks skipped).
  With `-s` appended to the boot-args the same boot reaches an interactive
  single-user root shell on serial (`localhost:/ root#`, `uname -a` ->
  Darwin 27.2.0 arm64, `/dev/md0 on / (apfs, local, read-only, journaled)`);
  the ramdisk ships `bash`, `mount_apfs`, `newfs_apfs`, `fdisk` and `hdik`
  for in-guest provisioning experiments.
  Remaining noise: `kernelmanagerd` dies entering its sandbox
  (temporary directory EIO) and launchd waits on IONVRAM matching; the
  `enable_usb` checkpoint had not completed within the TCG window.

The Pi pack with the real merged TrustCache (18,863 entries from four
modules, plus the ramdisk module via the multi-module container path)
produces `kernel_2712_macos27_realTC.img`; with `--with-ramdisk` the DT
carries the boot-ramdmg extents for the 356 MiB Restore RAMDisk.

### PCIe OS-disk boot attempt

`boot_vma2_pcie.py` (virtio-blk, GICv2) with a GPT-wrapped OS container
image (`malum-xlate/wrap_apfs_gpt.py`, added here with tests — the guide's
referenced wrapper did not exist in-tree) boots to `mount-complete volume
Macintosh HD` (`disk1s1`). Two findings: the GPT entry must carry the APFS
GUID with exact mixed-endian field encoding (`ef57347c-0000-aa11-aa11-…`
bytes) or XNU never claims the partition as APFS media; and launchd
ignition then fails looking up the Preboot volume (role `0x10`), which the
raw OS container does not contain — creating Preboot/VM/Data and binding
the volume group is the on-device `apfs_grow` provisioning step from
guide milestone 11, not something to fake offline. The ramdisk boot above
remains the deepest verified boot.

## Pi 5 home test plan (Pi 4B as console/netboot host)

The user has a spare Pi 4B at home and UART jumpers are already wired
between the boards (no Pico BMC needed):
Pi4 pin 8 (TX) -> Pi5 pin 10 (RX), Pi4 pin 10 (RX) -> Pi5 pin 8 (TX),
GND pin 6 <-> pin 6. Both are 3.3 V logic; do not connect 5 V/3.3 V rails.

Pi 4B prep: `enable_uart=1` in config.txt (PL011 on header pins as
`/dev/ttyAMA0`), remove `console=serial0` from cmdline.txt, and disable
`serial-getty@ttyAMA0` so its login prompt does not drive the Pi 5 RX.
Console capture: `screen /dev/ttyAMA0 115200` (Ctrl-A H to log). The Pi 5
side already sets `enable_uart=1`/`uart_2ndstage=1` in
`malum-xlate/config.pi5.txt`, so bootloader + kernel serial (`serial=3`)
land on those pins.

Staged on the host (not yet run against hardware):
- `build/tftp/kernel_2712.img` + `config.txt` — final packed image for
  EEPROM netboot test against an already-prepared SD card (zero card risk;
  needs a LAN DHCP/TFTP server, e.g. dnsmasq proxy-DHCP on the Pi 4B, and
  a Pi 5 EEPROM BOOT_ORDER that tries network boot).
- `build/pi-firmware/` — start4.elf/fixup4.dat/bootcode.bin/DTB for the
  SD provisioner's EFI partition.

Home sequence: (1) check the existing SD card layout first; (2) netboot
the staged kernel against it with the Pi 4B logging serial; (3) only then
test `pi5_provision_sd.py --execute` on a spare card, followed by the
on-device apfs_grow expansion/Preboot/VM/Data + volume-group steps.

Executed 2026-12-13 (user home, Pi 4B SSH + UART): the 256 GB card was
wiped and provisioned from the Pi 4B (`/dev/sda`, verified GPT/EFI/APFS
heads), the Pi 5 booted the final kernel from it to APFS mount-complete
and launchd, then watchdog-reboot-loops on the missing Preboot volume
(expected). A BaseSystem single-user variant kernel (`-s`, `rd=disk0s2`)
was then placed on the EFI partition (OS kernel kept as
`kernel_2712_os.img`) and boots the Pi 5 to a `-sh-3.2#` shell on the
BaseSystem root (`macOS Base System`, mount-complete disk3s1).
`diskutil` exists in BaseSystem but refuses to run in single-user mode
(DiskManagement framework unavailable); `newfs_apfs` works in SU (proven
in QEMU, options must precede the device). Remaining provisioning:
expand the OS container (13.6->160 GiB, needs APFSContainerResize via a
guest tool — `malum-xlate/apfs_grow.c` sources exist but no SDK-built
binary; delivery via EFI FAT + mount_msdosfs or serial is unsolved),
create Preboot/VM/Data with `newfs_apfs -A -v <name> -R <role> rdisk<N>`,
populate Cryptexes/OS from the SystemOS image, bind the volume group,
then restore `kernel_2712_os.img` as the boot kernel.

### Provisioning achieved on hardware (2026-12-13, late session)

`grow_tool` (arm64e, `APFSContainerResize` via `dynamic_lookup`, ad-hoc
signed with `ld64.lld -adhoc_codesign`, CDHash `9cf8549f…` injected into
TrustCache module 0 by `malum_pack.py --extra-bins`) runs on the Pi 5.
Delivery that works: write the binary raw at offset 0 of partition 5 on
the Pi 4B, then in-guest
`dd if=/dev/rdisk0s5 of=/Volumes/grow_tool bs=512 count=98` (the 16 pad
bytes are harmless). AMFI only kills it when unsigned ("Killed: 9").

Provisioned with it, verified from host `fsapfsinfo`/checkpoint scan:

- Base container: resized 1.72 -> 3.00 GiB (451584 -> 786432 blocks,
  `rc=0`); VM (role 0x8) and Preboot (role 0x10) created; newest
  checkpoint xid 99 lists 3 volumes. Block 0 can be a stale checkpoint -
  scan the descriptor area at `chkpt_desc_base_addr` for the newest NXSB.
- OS container: resized 13.3 -> 160 GiB (41,943,040 blocks); volumes
  `disk3s1` Macintosh HD, `disk3s2` VM, `disk3s3` Preboot, `disk3s4` Data
  (`newfs_apfs -A -v <name> -R <role> rdiskN`; options must precede the
  device; re-running reports "role already exists" (errno 17), which is
  how the existing ones were confirmed).

Two remaining blockers, both now precisely characterised:

1. **OS-root boot fails ignition's Preboot mount with errno 13 (EACCES)**
   at `/System/Volumes/Preboot`, with *no* APFS kernel log at all — so it
   is denied above APFS. A userspace `mount_apfs /dev/disk3s3 /Volumes`
   from SU succeeds (`mount-complete volume Preboot`), and in a BaseSystem
   SU boot the system itself mounts its own Preboot at
   `/System/Volumes/Preboot` fine. So the denial is specific to ignition's
   call on the OS root (possibly the sealed-root mount point or MACF).
2. **OS root needs the Cryptex**: OS-root single-user panics in launchd
   with `Library not loaded: /usr/lib/libSystem.B.dylib (no such file, no
   dyld cache)`. Host inspection of the OS image confirms `usr/lib/
   libSystem.B.dylib` and `System/Library/dyld/` simply do not exist; the
   OS root carries only symlinks `System/Cryptexes/{OS,App,ExclaveOS,
   Rosetta} -> ../../System/Volumes/Preboot/Cryptexes/...`. So
   `Preboot/Cryptexes/OS` must be populated from `Cryptex1,SystemOS`.
   That volume is sealed (`APFS_INCOMPAT_SEALED_VOLUME`) and:
   - guest `mount_apfs /dev/disk0s4 ...` -> errno 79 EFTYPE
     (`unable to mount from /dev/disk0s4: 79`), needs `-P im4p -M im4m`
     authentication that we cannot produce (no Apple-signed manifest);
   - host `libfsapfs` opens unsealed images fine (verified by mounting the
     OS image and listing it) but cannot list the sealed cryptex.
   Next experiments, in order of cost:
   a. **RESULT: asr route not needed but auth route also fails.** The IPSW
      does ship a vma2 cryptex ticket —
      `Firmware/Manifests/restore/cryptex1/macOS Customer/
      apticket.vma2macosap.im4m` (3472 B) — and
      `Firmware/141-12293-176.dmg.aea.root_hash` (229 B, IM4P type `cssy`).
      Mounting with both
      (`mount_apfs -P root_hash.im4p -M apticket.im4m /dev/disk0s4 ...`)
      still returns EFTYPE 79, so the seal check rejects it independently
      of those blobs.
   b. **RESULT: BaseSystem dyld stopgap is blocked by the same wall.**
      BaseSystem's `System/Library/dyld/dyld_shared_cache_arm64e*` and
      `usr/lib` were copied into `Preboot/Cryptexes/OS` (1.4 GiB landed),
      but the OS root still panics with `Library not loaded:
      /usr/lib/libSystem.B.dylib (no such file, no dyld cache)` because
      `/System/Volumes/Preboot` is empty at that point — the Cryptex lives
      inside the very volume whose mount is denied.
   c. Therefore the **ignition preboot EACCES is the single gate** and must
      be solved first. Result of the first experiments (BaseSystem SU):
      - `mount_apfs /dev/disk1s3 /Volumes` -> **mount-complete**
        (same volume, same session).
      - `mount_apfs /dev/disk1s3 /System/Volumes/Preboot` -> **Operation
        not permitted** (the errno 13 ignition reports), reproduced
        deterministically. So the failure is *path*-dependent, not
        volume-dependent.
      - `umount /System/Volumes/Preboot` -> also **Operation not
        permitted** (the path is a protected system mount there).
      - mounting the same volume twice at `/Volumes` -> `Operation
        already in progress` (err 37), i.e. a double mount is reported
        differently from the EACCES.
      - Strong inference debunked: an OS-boot serial log shows **exactly
        one** `mount-complete` before ignition (`Macintosh HD` as root);
        nothing is mounted at `/System/Volumes/Preboot` when ignition
        mounts. So this is **not** a stacking collision.
      - `/System/Volumes/Preboot` in the OS image is a plain directory
        (`mode 755`, same as `/Volumes`), so a bad mount-point type is not
        it either. Neither sealed-root nor directory-permission theory
        survives.
      - `_mountlist` is **not** a symbol in the real kernelcache (only
        `_rootvnode` resolves), so the deferred-thread mountlist probe
        would need a different anchor and is not a cheap option.
      Next cheap experiment: in BaseSystem SU, mount any volume at an
      *unoccupied* path under `/System/Volumes` (e.g. `/System/Volumes/VM`,
      which is an empty dir) and compare with `/Volumes`. If that also
      returns EPERM, the denial is a policy over the `/System/Volumes`
      subtree rather than about the specific path; if it succeeds, the
      denial is specific to a path that was mounted earlier in that boot.

      **Results (one BaseSystem SU boot, kernel with grow_tool v1):**
      - control: `mount_apfs /dev/disk3s3 /Volumes` -> mount-complete (OK)
      - `mount_apfs -u 0 -g 0 /dev/disk3s3 /Volumes` (reproduces the
        `uid = 0, gid = 0` in ignition's log) -> **mount-complete**, so the
        owner-mount theory is **rejected**
      - `mount_apfs /dev/disk3s3 /System/Volumes/VM` (unoccupied dir) ->
        **Operation not permitted** -> the denial is a **policy over the
        `/System/Volumes` subtree**, not about the specific path, volume or
        mount flags
      - counter-example from the same boot: **launchd (pid 1) mounted
        `/System/Volumes/Preboot` successfully** (`disk2s3
        mount-complete`), so the operation is permitted for the boot
        process and denied to a normal shell — the remaining question is
        what precondition/entitlement differs in the OS-root boot.
      Remaining leads: compare the OS image's `/System/Volumes` against
      BaseSystem's (ownership/flags/firmlink state); check whether the OS
      root's Preboot mount point is expected to be created by
      `apfs_boot_util` before ignition; and determine whether ignition's
      EPERM is really `mount(2)` or a preceding auth step that reports 13.

      **Root cause of the EPERM found (BSD flags):** `/System` (and
      `/System/Library`) carry the **`restricted`** flag
      (`drwxr-xr-x@ 10 0 0 restricted 320 /System`). Mounts placed under a
      restricted directory are refused with EPERM, which is why every
      `/System/Volumes/*` target fails while `/Volumes` succeeds, and why
      no APFS log line appears. Additional confirmations: a *different*
      volume (Base VM, `disk2s2`) at `/System/Volumes/VM` -> EPERM; OS
      Preboot at `/System/Volumes/Hardware` -> EPERM.
      Counter-example in the same boot: **launchd (pid 1) mounted
      `/System/Volumes/Preboot` successfully**, i.e. the boot process is
      permitted while a shell is not. The open question is therefore why
      the OS-root ignition is refused when the BaseSystem one is not.
      Promising next avenue: mount Preboot **from kernel context** (the
      pi5 kext could call `vfs_mount` after APFS has loaded, bypassing the
      userspace entitlement check), or find the entitlement/context that
      ignition needs on the OS root.

      **Workaround that got past dyld:** because the OS root is mounted
      RW and `/System/Volumes/Preboot` is a real directory *inside that
      filesystem*, BaseSystem's `usr/lib` and `System/Library/dyld` were
      copied into `<OS root>/System/Volumes/Preboot/Cryptexes/OS` from a
      BaseSystem SU boot. Result on the next OS-root boot:
      - the `Library not loaded: /usr/lib/libSystem.B.dylib` panic is
        **gone** (dyld now finds the Cryptex content via the root FS), so
        the dyld wall is passed;
      - ignition still reports `preboot: failed to mount preboot: 13`
        (the mount is genuinely not happening) and then **hangs** with no
        further kernel or userspace output, HDMI blank, no panic and no
        reboot. That hang is the new state of the blocker: launchd/ignition
        does not abort, but does not proceed either.
      - Same boot also logs `apfs_extract_root_hash_arm: could not
        retrieve system-volume-auth-blob from device tree` earlier, i.e.
        the root volume is mounted without a seal authenticator (expected
        for this port, unrelated to the EPERM).
      Next diagnostics, in order: (1) get a stack of the hung launchd
      (kdp over UART with `debug=0x14e` is already configured, needs an
      lldb/`kdp` client); (2) kernel-side `vfs_mount` of Preboot from the
      pi5 kext before launchd starts, so ignition's own mount finds it
      already mounted (it tolerates `EALREADY` differently than EPERM —
      worth testing); (3) neutralise the restricted-flag denial for the
      Preboot target specifically.

      **OS-root single-user remains unusable:** with the same root-FS
      Cryptex copy, the `-s` (OS SU) boot still panics with
      `Library not loaded: /usr/lib/libSystem.B.dylib`. SU resolves that
      path literally, whereas the normal local boot resolves it through
      `System/Cryptexes/OS -> ../../System/Volumes/Preboot/Cryptexes/OS`
      into our copy. So only the local (non-SU) boot gets past dyld, and
      the remaining work must happen without an OS-root shell.

      State of the card at end of session: Base 3 GiB container with
      VM+Preboot; OS 160 GiB container with VM/Preboot/Data; OS root
      filesystem contains the Cryptex stopgap copy; EFI holds
      `kernel_2712.img` (OS-SU variant at the end), `kernel_2712_os.img`,
      `kernel_2712_su_tc.img`, and `grow_tool`. Boot behaviour: OS local
      boot reaches ignition, logs `preboot: failed to mount preboot: 13`,
      then hangs with a blank HDMI display (no panic, no reboot).

      **Comparison with the repo's own working recipe** (porting guide
      milestone 11) narrows what is still missing:
      - Guide: `Preboot` `-R b`, `VM` `-R v`, `Data` `-R d` **populated
        from Apple's `/System/Library/Templates/Data`**, and `Macintosh HD`
        (System) + `Data` **bound into an APFS Volume Group via
        `AppleAPFSUserClient` selector 41**, after which `launchd` mounted
        `/System/Volumes/Preboot` and `apfs_boot_util` stitched
        `/System/Volumes/Data`.
      - Ours: roles are correct (`role` field at `0x3C4` reads 1 = System
        for both the OS root and the BaseSystem volume, verified on the
        shipped images), but **Data is empty and no volume group is
        bound**.
      - Ordering hypothesis for the EPERM: `SF_RESTRICTED` on `/System`
        must not yet be in force when the boot process mounts Preboot. In
        the BaseSystem boot, launchd's mount succeeded; on the OS root it
        does not. If the flag is applied by the boot process itself, a
        root volume mounted without a seal authenticator (our case: the
        log shows `could not retrieve system-volume-auth-blob`) may get
        the restricted flags earlier, which would explain the asymmetry.
      Next actions: (a) populate Data from
      `/System/Library/Templates/Data` and bind the volume group
      (selector 41 via `apfs_grow`-style tooling), then retry; (b) if the
      EPERM persists, mount Preboot from kernel context before launchd
      starts, which sidesteps the ordering question entirely.

      **Progress: EPERM bypassed, ignition advances past preboot.**
      - Data volume populated from `/System/Library/Templates/Data`
        (1.1 GiB, 19k inodes). Result: preboot mount still EPERM, so Data
        content alone is not the trigger.
      - The restricted path was then sidestepped: on the OS root the
        directory `System/Volumes/Preboot` was renamed to `Preboot.orig`
        and replaced with a **symlink to `/Volumes`** (the one target
        proven mountable). `/Volumes` itself is not writable (mkdir there
        returns EPERM), which is why the link points at the directory
        rather than a subdirectory.
      - Next OS boot no longer reports EPERM. Ignition now logs
        `preboot: failed to open preboot mount point: 0` and **continues**
        to `cryptex1 sniff: detecting cryptex1 directory`, where it hangs
        (no panic, blank display). So the restricted-path denial is
        bypassable and the blocker has moved one stage later: the Cryptex
        directory is not present at the sniff point because nothing is
        actually mounted at the target during boot.
      Next: make the sniff target real — e.g. point the symlink at a
      directory that holds the Cryptex content on the root filesystem
      (a copy already exists under `System/Volumes/Preboot.orig/
      Cryptexes/OS` from the earlier stopgap), or have Preboot genuinely
      mounted there before the sniff.

      **Result of pointing the symlink at the root-FS Cryptex copy:**
      `Preboot -> Preboot.orig` was installed and verified
      (`/System/Volumes/Preboot/Cryptexes/OS` resolves to `System usr`).
      The next OS boot behaves identically to the `/Volumes` variant:
      `preboot: failed to open preboot mount point: 0`, then
      `cryptex1 sniff: detecting cryptex1 directory`, then **hang** (no
      panic, blank display, no further serial output). Having files at the
      path is therefore not sufficient — the sniff evidently expects the
      Preboot **volume** to be mounted there, not a directory in the root
      filesystem.
      Converging conclusion for the next session: the mount itself must
      happen, and it must happen from a context the restricted-path check
      allows. The two viable routes are (a) mount Preboot from kernel
      context before launchd runs (pi5 kext, `vfs_mount`), or (b) find the
      entitlement/context `launchd` has on the BaseSystem boot that it
      lacks here. A kdp stack of the hung launchd would confirm exactly
      where it blocks and is the cheapest next diagnostic.

      **Prior art found in the repo's own bench patchers (next concrete
      action):** `malum-xlate/patch_boot26_full.py` applies a patch group
      that has never been carried into the reproducible pack pipeline and
      that targets exactly the keystore/XART/SEAL services whose absence
      produces "boot proceeds then blocks silently" symptoms:
      - `AppleVPKeyStore` `_avp_late_init+0x74` (`0xfffffe00089a86a8`):
        skip `waitForMatchingService("AppleVirtualPlatformSealedRegisters", -1)`
      - `_hw_crypt` (`0xfffffe00089a88e0`): in-kernel AES-256-CBC instead of
        an infinite `IOAESAccelerator` wait
      - `_xart_seed_call+0x6c` (`0xfffffe00089a8b48`),
        `_xart_seed_storage_call+0x6c` (`0xfffffe00089a8bdc`),
        `_xart_seed_status_call+0x6c` (`0xfffffe00089a8c70`),
        `_xart_locker_call+0x6c` (`0xfffffe00089a8d04`):
        `callPlatformFunction waitForFunction 1 -> 0`
      - `AppleVirtualPlatformXART` `initialize_key`/`load`/`save`
        (`0xfffffe0008aad5f4`, `0xfffffe0008aad76c`, `0xfffffe0008aadac0`):
        operate purely in RAM
      - `AppleKeyStore::secureRoot()` (`0xfffffe00089ae008`): return false
      These addresses are in the same `vma2` `26B131` kernelcache, so they
      can be folded into `one_time_patches()` in `inject_el1_shim.py`
      (with byte verification per site) rather than reusing the bench
      patcher, which mutates a specific historical image. Also relevant:
      patch 3j already makes root mounting work without an ARV blob, so
      these keystore patches are the next untried lever on the
      cryptex/ignition stage.

      **Result: keystore/XART patches applied — sniff hang unchanged.**
      The patch group (minus the `_hw_crypt` AES body, which needs the
      corecrypto routine addresses) is now part of
      `inject_el1_shim.one_time_patches()` with per-site byte
      verification: `_avp_late_init+0x74` skip-SealedRegisters-wait,
      four xART `waitForFunction 1 -> 0` sites, three
      `AppleVirtualPlatformXART` method prologues -> `ret`, and
      `AppleKeyStore::secureRoot+4` -> `mov w0,#0; ret`. The repacked
      kernel (`kernel_2712_os_ks.img`) boots identically:
      `preboot: failed to open preboot mount point: 0`, then
      `cryptex1 sniff: detecting cryptex1 directory`, then hang. So the
      silent block is **not** in the keystore/XART/secureRoot path.
      Remaining suspect: the sniff itself waiting on the mounted Preboot
      volume (or an XPC service that only exists after a successful
      preboot mount). The next step is a kdp stack of the hung launchd;
      the keystore patches stay in the pipeline because they are correct
      for this platform and were required by the maintainer's bench boots.
      Note `/usr/lib/libignition*` is not present in BaseSystem
      (`ls /usr/lib | grep -i ignit` empty) — ignition appears to live
      inside launchd itself, so source-level flag inspection is not
      available from that image.

Status at end of 2026-12-13: Pi 5 is at the BaseSystem single-user
prompt (stable, watchdog disabled in SU); OS Preboot is mounted at
`/Volumes` with an empty `Cryptexes/OS` created. UART wiring Pi4B<->Pi5 GPIO
header verified end-to-end (115200, Pi 4B `ttyAMA0` via `enable_uart=1` +
`dtoverlay=miniuart-bt`, serial-getty disabled; Pi 5 default routes
UART10/AMA10 to GPIO, `enable_uart=1` remaps UART0 there for macOS).
Provisioner `grow_tool` (Mach-O arm64e, `APFSContainerResize` via
dynamic_lookup) is built at `build/work/grow_tool` (gitignored) and
staged on the card EFI partition and on the Pi 4B, but in-guest execution
is not yet proven: serial transfers into the SU shell corrupt under
burst input (PL011 FIFO drops past ~35-char bursts, CR/LF submission
quirks, tmux/screen pty interactions). BaseSystem SU has no
python/base64/openssl/mount_msdosfs/mount_exfat helpers that work
(msdosfs and exfat kexts are not in the boot KC and standalone kmutil
refuses them; `diskutil` refuses in SU without diskarbitrationd).
Most reliable next path: boot BaseSystem in *normal* mode and use GUI
Terminal `diskutil apfs resizeContainer/addVolume` + cp for Cryptexes,
or a paced (<=8-byte chunk) serial transfer of grow_tool to a tmpfs
mountpoint (`mount_tmpfs` on /Volumes works and persists in SU).

## Still open

- Section 6 blank-SD provisioning: `malum-bmc/host/pi5_provision_sd.py`
  implements the documented layout (EFI 512 MiB / Base 3 GiB / OS 160 GiB /
  Cryptex 8 GiB / Data remainder) as a dry-run-first host tool with target
  identity/mounted-device refusals, source size+APFS-magic validation, and
  synthetic unit tests. It was executed successfully on the user's real
  256 GB card via the Pi 4B (`sgdisk -g` needed for MBR->GPT replacement;
  layout, EFI contents and APFS slice heads verified read-only afterwards).
  Online APFS expansion/volume-group creation remains the documented
  on-device `apfs_grow` step (TRACE Q5 layout answered).

### First Pi 5 hardware boot (2026-12-13)

The provisioned card boots the packed kernel on physical Pi 5 hardware:
stage-1 relocator -> EL2 stub (4-core PSCI) -> XNU -> RavynPi5SDHCI ->
GPT `macOS27-OS@3` -> APFS mount-complete `Macintosh HD` -> launchd ->
ignition stops at the missing Preboot volume and the watchdog reboot-loops
the boot. Pi 4B UART capture (GPIO header, cross-wired pin8<->pin10,
115200): the Pi 5 factory default routes UART10 (`ttyAMA10`) to the GPIO
header; `enable_uart=1` remaps UART0 there instead, which the macOS card
needs because XNU binds UART0. Pi 4B prep that worked: `enable_uart=1` +
`dtoverlay=miniuart-bt` (frees PL011 as `/dev/ttyAMA0`), no serial console
in cmdline, serial-getty disabled.

QEMU note: the hybrid-DT ramdisk boot that succeeded once (SU5) now hangs
deterministically after the first SMC trap on gic-version=3 (sampled PC in
a CNTVCT/shared-counter spin, EL2 timer/SMP rendezvous area), while the
gic-version=2 PCIe configuration boots reliably. Use gic-version=2 for
hybrid/PCIe QEMU boots.
- The QEMU run stalls at launchd's `enable_usb` checkpoint (blocking
  "standardRestore" USB wait with no USB host device present), and
  `kernelmanagerd` dies entering its sandbox (temporary directory EIO)
  on the read-only ramdisk root; both are post-launchd Restore-mode
  behavior to investigate, not kernel bring-up blockers.
- TRACE question Q1 (upstream `MALUM_PROBES_DIR` contents) is now moot for
  import purposes (in-repo reconstruction), though upstream's exact
  `resolve_placeholders`/`nvram` semantics remain unverifiable. Q4
  (TrustCache set) is answered for the kernel/OS/SystemOS/AppOS/ramdisk
  modules above. Q6 (UART capture) is answered in practice by the QEMU
  monitor/serial procedure. Q2/Q3 are answered above.

All downloaded/built artifacts live under gitignored `build/`; the working
tree is otherwise clean.

### Final experiments of 2026-12-13 (after midnight push)

- `chflags 0` / `chflags -R 0` on the OS root's `System/Volumes` (SIP is
  off in-kernel via patch 3j) does clear the flag there
  (`ls -lOd` shows `-`), and the `Preboot` symlink was converted back to a
  real empty directory with no flags. The next OS boot nevertheless
  reports `preboot: failed to mount preboot: 13` again, i.e. the EPERM is
  not decided by the immediate target's flag alone (the parent `/System`
  remains `restricted`, and the check appears to consult the ancestor
  chain/inherited state rather than the mount point's own flags).
- With `Preboot` as a symlink to the root-FS Cryptex copy, ignition
  instead logs `failed to open preboot mount point: 0` and advances to
  `cryptex1 sniff`, where it blocks. So the symlink changes which failure
  fires but the Cryptex still is not usable, because nothing is mounted.
- Conclusion carried forward: the mount must be performed by a context
  the restriction allows. Cheapest next diagnostics remain (a) kdp stack
  of the hung launchd, (b) kernel-side `vfs_mount` from the pi5 kext
  after APFS loads, or (c) patching the kernel's restricted-mount check
  (the site is not yet identified).

### 2026-12-14 (night): mount-policy root cause found in QEMU and patched

Work done while the board was off, entirely in QEMU plus host-side image
inspection.

**1. The path-dependent mount denial has a name.** Booting the QEMU
Restore RAMDisk to single-user and mounting a tmpfs at a normal path vs.
under `/System` reproduces the failure without any hardware:

```
mount_tmpfs -s 8m tmpfs /mnt1            -> succeeds
mount_tmpfs -s 8m tmpfs /System/Library  -> System Policy: mount_tmpfs(9) deny(1) file-mount /System/Library
mount_tmpfs -s 8m tmpfs /private         -> System Policy: mount_tmpfs(11) deny(1) file-mount /private
```

So the shell-level EPERM is the sandbox/AppleSystemPolicy `file-mount`
rule, evaluated by `sb_evaluate_internal` with op id 23. A gdb session on
the QEMU stub (break on `_sb_event`, which prints the denial) gives the
exact entry point:

- `_hook_mount_check_mount` at `0xfffffe00099deef8` is the single MACF
  hook for `mount(2)` checks; it builds the eval args, sets `w8 = 23`
  (`file-mount`) and calls `_sb_evaluate_internal`, returning its verdict.
- `one_time_patches()` in `malum-xlate/inject_el1_shim.py` now replaces
  its prologue with `mov w0, #0; ret` after byte-verifying both the
  prologue (`bti c; pacibsp`) and the `mov w8, #23` op-id site.
- Verified in QEMU: after the patch the same `mount_tmpfs` at
  `/System/Library` succeeds and no `System Policy: ... deny` line is
  printed. `./scripts/check.sh` passes.

Note: ignition's own failure is **silent** (no `System Policy:` line in
any OS-boot serial log), unlike the shell case, so the patch is the
leading candidate rather than a proven fix for ignition. It is scoped to
mount checks (open/exec/ioctl policy still applies); removal criterion is
implementing the SSV/ASP trust chain and platform-binary mount
entitlements.

**2. QEMU harness pitfall (important).** The Restore-RAMDisk boot uses
`vma2_qemu.dt`, which has no QEMU-wired `/arm-io/pcie` node, so
`virtio-blk-pci` devices never probe — the only disks visible are the
ramdisk (`disk0` = physical, `disk1` = its synthesized APFS container,
`729088` blocks). Every earlier "QEMU provisioning" attempt therefore ran
`newfs_apfs`/`grow_tool` against the **ramdisk** container (`91136`
blocks), not the attached OS image; the binary delivered by
`dd if=/dev/rdisk0` was APFS metadata, hence `cannot execute binary
file`. Disks require the `boot_vma2_pcie.py` DT (GICv2 + PCIe wiring).

**3. Sealed cryptex: host inspection and the real extraction route.**
- 7-Zip 25.01 (`/usr/lib/7zip/7z` in Debian `7zip`) reads the sealed
  `FizzB26B131.arm64eSystemCryptex` container and lists its tree
  (6,768 files, 1,381 folders).
- The files are decmpfs-compressed with **type 14** (new in this build)
  and the payload in `com.apple.ResourceFork`; extracting on the host
  yields zero-length data forks, so libfsapfs/7-Zip are not sufficient.
- The correct route is in-guest: the XNU APFS + decmpfs stack reads them
  transparently, so `mount_apfs -o ro` of the 8 GiB Cryptex partition
  (if the sealed-check accepts read-only) plus `cp -R` gives the real
  content. Earlier attempts never passed `-o ro`.
- Prepared for the next hardware session: `kernel_2712_su_mp.img`
  (BaseSystem SU + mount patch + `grow_tool_v2`), `kernel_2712_os_mp.img`
  (OS boot + mount patch), and `build/work/pi5_cryptex_install.py`, which
  probes `mount_apfs -o ro|rdonly|ro,nobrowse` on `/dev/disk0s4`, falls
  back to `-P/-M` with the IPSW root hash + `apticket.vma2macosap.im4m`,
  then (with `--copy`) installs the real cryptex into
  `<OS Preboot>/Cryptexes/OS` via `OS.new` + atomic rename.

Next session: install `kernel_2712_su_mp.img`, run
`pi5_cryptex_install.py ... ` (probe), then `--copy`; install
`kernel_2712_os_mp.img` and check whether ignition now mounts
`/System/Volumes/Preboot` and advances past `cryptex1 sniff`.

### 2026-12-14: sealed SystemOS accepts a read-only mount (verified)

`boot_vma2_pcie.py` (which does probe virtio-blk-pci, unlike the RAMDisk DT)
with the cryptex container GPT-wrapped (`wrap_apfs_gpt.py`) and used as
`rd=disk1s1` mounts the sealed volume read-only:

```
BSD root: disk1s1
apfs_vfsop_mountroot: apfs: mountroot called!
disk1s1 mounting volume FizzB26B131.arm64eSystemCryptex
disk1s1 mount-complete volume FizzB26B131.arm64eSystemCryptex
panic: Process 1 exec of /sbin/launchd failed, errno 2
```

The panic is expected (the cryptex contains no init). The important part:
with the read-only root-hash bypass (patch 3j), the sealed check accepts a
**read-only** mount, so `mount_apfs -o ro` of the card's Cryptex partition
should succeed and `cp -R` then yields the real, decmpfs-decoded content —
no host-side decmpfs work needed.

Harness notes for that run: it needs `ipxe-qemu` (for `efi-virtio.rom`) in
the container, and its `--trustcache` argument must be a **single unwrapped
module** (`tc_module0.bin`, extracted from the packed multi-module
container), because the script prepends the external 8-byte header itself.
`--extra-args` must be passed as `--extra-args=-s` (a bare `-s` is parsed
as an option), and the cryptex-as-root boot needs ~150 s of TCG before it
reaches mountroot.

### Next hardware session: exact sequence

1. Card in Pi 4B reader; copy `kernel_2712_su_mp.img` over
   `/boot`-equivalent EFI `kernel_2712.img`; optionally stage the cryptex
   root hash/ticket at p5 offsets `0x10000`/`0x20000` (`bs=512 skip=128`
   / `skip=256 count=7`) for the authenticated fallback.
2. Card in Pi 5, power on. On the Pi 4B:
   `python3 ~/malum-stage/pi5_cryptex_install.py /dev/ttyAMA0 /tmp/cx.log`
   (probe only). Expected: `mount-complete` for
   `FizzB26B131.arm64eSystemCryptex` via one of the `-o ro` variants.
3. Re-run with `--copy` to install the real content into
   `<OS Preboot>/Cryptexes/OS` (ditto, falling back to `cp -R`). This is a
   multi-GB copy on the SD card and can take a long time.
4. Card back to Pi 4B; install `kernel_2712_os_mp.img`; card to Pi 5 and
   power on with serial capture. Check whether ignition now logs
   `mount-complete volume Preboot` and advances past
   `cryptex1 sniff`.
5. If ignition still fails, the mount-policy patch can be excluded as the
   cause and the next probe is a gdb/kdp session on the OS boot.

### 2026-12-14: cryptex user-mount is refused even when pristine

Two hardware facts from the live BaseSystem SU shell:

1. The earlier `fsck_apfs` confusion was real damage, now fixed: an earlier
   `newfs_apfs ... /dev/rdisk3` had created `Preboot` and `VM` volumes
   **inside the 8 GiB cryptex partition** (p4), because the synthesized
   disk number at that moment was not the OS container. p4's container
   reported `NXSB` with 706,560 blocks but held three volumes
   (`FizzB26B131.arm64eSystemCryptex`, `Preboot`, `VM`). The partition was
   rewritten from the pristine `141-12293-176.raw`
   (`sha256 51af8c0b45364da2c0156bf552645ebbb453672f75686263c087c337bee299f9`,
   690 x 4 MiB) and verified byte-identical by reading it back.
   The OS container on p3 was separately verified intact:
   `Macintosh HD` / `VM` / `Preboot` / `Data`, 41,943,040 blocks.

2. **With the pristine container the hardware mount still fails**:
   `mount_apfs -o ro /dev/{r,}disk0s4 /Volumes/cx` ->
   `apfs_vfsop_mount:2754: unable to mount from /dev/disk0s4: 79`
   (EFTYPE), with no `nx_mount` line at all, and identically with
   `-P root_hash -M apticket`, `-o rdonly`, `-o ro,nobrowse`.
   `fsck_apfs -n /dev/rdisk0s4` reads the same container fine and reports
   the sealed volume OK, so the device and container are good.
   Meanwhile the *same* pristine image mounts read-only as **root** in
   QEMU (`boot_vma2_pcie.py`, `rd=disk1s1`). Conclusion: on this build the
   read-only mount of the sealed cryptex works only through the mountroot
   path, not through `apfs_vfsop_mount`, so `mount_apfs` cannot be used to
   install the real cryptex. Installing it would need the mountroot path
   or the real cryptexd/Cryptex1 validation flow.

Consequence for the boot: the Preboot volume (p3s3) already contains the
BaseSystem-derived `Cryptexes/OS` stopgap, so the mount-policy patch can
be tested without the real cryptex. Next step is to boot the OS kernel
with `_hook_mount_check_mount` patched and see whether ignition now mounts
Preboot and advances past `cryptex1 sniff`.

### 2026-12-14: OS boot with the mount-policy patch — root mount EIO

The OS kernel with `_hook_mount_check_mount` patched
(`kernel_2712_os_mp.img`) reached IOFindBSDRoot and then failed to mount
the OS container:

```
BSD root: disk0s3
apfs_vfsop_mountroot: apfs: mountroot called!
disk3: I/O error.
apfs_vfsop_mount:2650: unable to root from devvp (root_device): 5
apfs_mountroot failed: 5
... hfs_mountroot failed: 5 / cannot mount root, errno = 19
```

Checks done before drawing a conclusion:

- Media is intact: GPT is correct (`p3` 160 GiB at LBA 7,342,080, `p4`
  8 GiB at LBA 342,886,400); reading `p3` on the Pi 4B shows `NXSB` with
  41,943,040 blocks, `p4` `NXSB` with 706,560.
- Read-only SDHCI was *not* the difference: the driver logs `ro=` at
  bring-up, and **every previously successful OS boot also shows
  `ro=1`** (`pi5-os2.log`, `pi5-last.log`, `pi5-ks.log`), exactly like the
  failing boot. The old working `kernel_2712_os.img` also carries no
  `ravyn_sdhci_rw` boot-arg (checked on the card), so that theory is dead.
- Working hypothesis: APFS needs to replay/clean a checkpoint after the
  recent guest read-write mounts in BaseSystem single-user, and a
  read-only mount cannot perform that write. A pack with
  `ravyn_sdhci_rw=1` (`kernel_2712_os_mp_rw.img`, sha `33e8e13e`) is
  installed on the card and not yet booted.
- If the RW boot still fails, the next step is to inspect the exact APFS
  read that fails (gdb on the QEMU PCIe harness, which can reproduce a
  disk-root mount) rather than guessing.

### 2026-12-14: one-command build path and reproducibility

The chain is now executable end to end:

```
python3 malum-xlate/build_pi5_boot.py \
  --kernelcache-im4p <kernelcache.release.vma2> \
  --device-tree-im4p <DeviceTree.vma2macosap.im4p> \
  --trustcaches <a.tc,b.tc,...> --root-dev disk0s3 \
  --lzfse-so <liblzfse.so> --out build/work/kernel_2712.img
```

Six stages, each a subprocess with explicit argv: IM4P unwrap (kernelcache +
DeviceTree), translate, shim/one-time patches, kext build+inject, pack. Inputs
are validated before any stage; `--expect-build 26B131` reads
`SystemVersion.plist` and refuses a mismatched IPSW; `--dry-run` prints the
plan.

Reproducibility measured on real inputs: two builds with the same
`--random-seed` are byte-identical (`sha256 59afa48f58d1cceb…`), and two builds
without it differ in exactly one 256-byte run at `0x79904` — the DeviceTree
`random-seed` property, which `malum_pack.py` now lets the caller fix for
reproducible/test images (the default remains fresh `os.urandom(256)`; a fixed
seed must not be used for production images).

### 2026-12-14: OS boot reaches ignition and mounts Preboot on hardware

Booting the OS kernel with keystore patches + mount-policy patch +
`ravyn_sdhci_rw=1` (`kernel_2712_os_mp_rw.img`) on the Pi 5:

```
[RAVYN-SDHCI] ONLINE! ... ro=0
BSD root: disk0s3
apfs_vfsop_mountroot: apfs: mountroot called!
disk1s1 mount-complete volume Macintosh HD
libignition: preboot: mounting preboot: dev = /dev/disk1s3, uid = 0, gid = 0
apfs_log_op_with_proc: disk1s3 mount-complete volume Preboot, requested by: launchd (pid 1)
libignition: preboot: failed to open preboot group directory: 2
libignition: preboot: ignition failed: 2
dyld[1]: ignite() returned 2
... dyld cache not loaded / Library not loaded: /usr/lib/libSystem.B.dylib
```

Findings:
- The mountroot `EIO` is fixed by the writeable SDHCI mount: the container
  needed checkpoint replay after the guest read-write mounts, which a
  read-only mount cannot perform (`ro=0` in this boot vs `ro=1` before).
- **The mount-policy patch works on hardware:** launchd (pid 1) is allowed to
  mount `/System/Volumes/Preboot` and APFS logs `mount-complete volume
  Preboot`.
- The next gate is one step later: `libignition` tries to open the
  **preboot group directory** (`/System/Volumes/Preboot/<VolumeGroupUUID>`) and
  gets `ENOENT (2)` because the OS container has no APFS volume group —
  `Macintosh HD` (System) and `Data` were never bound. Because ignition then
  aborts (`ignition failed: 2`), the cryptex is never activated, which is why
  dyld then fails to load the shared cache/libSystem even though Preboot is
  mounted.
- Upstream's `malum-xlate/apfs_grow.c` already implements the bind:
  `apfs_grow vgadd <device> <vol_idx...>` via `AppleAPFSUserClient` selector 41
  (`methodContainerVolumeGroupAdd`). Built as arm64e ad-hoc
  (`cdhash e7d2497c...`), injected into the BaseSystem SU kernel
  (`kernel_2712_su_apfs.img`, sha `d5c8d511...`) together with grow_tool_v2,
  and staged for the next hardware session: run `vgadd` on the OS container,
  then create the `<VolumeGroupUUID>` directory in the OS Preboot volume.

### 2026-12-14: volume group bound; ignition needs DT apfs-preboot-uuid

In a BaseSystem SU boot (`kernel_2712_su_apfs.img`):

- `apfs_grow getrole disk2s1 N` showed the role selector is **0-based** over the
  container's volume list: 0 = Macintosh HD (role 0x1), 1 = VM (0x8),
  2 = Preboot (0x10), 3 = Data (0x40).
- `apfs_grow vgadd disk2s1 0 3` (AppleAPFSUserClient selector 41) never printed
  its result line — it blocks in kernel space after `spaceman_metazone_init`
  (killed/interrupted at 400 s and again at 900 s). However the transaction
  committed: the container checkpoint advanced (xid 920 -> 922), a subsequent
  Data mount logged `nx_volume_group_update:795` and `Destitch all firmlinks`
  (previously `Volume Data is not in a volume group`), and `ioreg -r -c
  AppleAPFSContainer -l` showed **both** Macintosh HD and Data with
  `VolGroupUUID = 5BCAC442-F60A-476A-9EA2-B4C6CC541280` (the Data volume's
  UUID). So the bind worked even though the userclient call did not return.
- Created `/System/Volumes/Preboot/5BCAC442-F60A-476A-9EA2-B4C6CC541280/` in
  the OS Preboot volume (the existing `Cryptexes/` stopgap stayed).

The next OS boot still logged `preboot: failed to open preboot group
directory: 2`, and the ignition config dump showed `volume group uuid   :`
**empty**. Cross-checking QEMU RAMDisk boot logs (where the DT sets
`apfs-preboot-uuid`) showed ignition printing that exact property as its
"volume group uuid", so the field is sourced from DT
`/device-tree/chosen/apfs-preboot-uuid` — not from APFS.

`malum_pack.py` gained `--preboot-uuid` (UUID-format validated) writing that
property for non-ramdisk boots. OS kernel `kernel_2712_os_pb.img`
(sha `35011274...`) was packed with
`--preboot-uuid 5BCAC442-F60A-476A-9EA2-B4C6CC541280` and installed for the
next boot.

### 2026-12-14: `boot-uuid` rooting requires patching IOUUIDMatching

With `/chosen/boot-uuid` set (the same UUID as `apfs-preboot-uuid`), XNU
switches root selection from `rd=disk0s3` to boot-uuid matching:

```
rooting via boot-uuid from /chosen: 5BCAC442-F60A-476A-9EA2-B4C6CC541280
!BSD
Waiting on <dict ... IOResources ... IOResourceMatch = ('IOBSD', 'boot-uuid-media')>
AppleFileSystemDriver: using apfs-preboot-uuid
AppleFileSystemDriver: publishing boot-uuid-media=disk2s1 (Macintosh HD)
... nvram write boot-picker-bringup-reason (18 bytes = missing-boot-media)
```

`IOUUIDMatching()` in XNU requires BOTH the `IOBSD` and `boot-uuid-media`
resources on `IOResources` (`IOResourcesMatchPropertyTable`). On this port the
`IOBSD` resource is never present when `IOFindBSDRoot` runs — every boot logs
`!BSD` after the 30 s wait — so the boot-uuid match times out and XNU takes the
`BSD_BOOTFAIL_MEDIA_MISSING` path (NVRAM write + recovery reboot). APFS did
publish `boot-uuid-media=disk2s1`, so only the `IOBSD` requirement blocks it.

Relaxing the serialized match literal from
`('IOBSD', 'boot-uuid-media')` to `('boot-uuid-media')` (`pb3`) did **not**
help: APFS still logged `publishing boot-uuid-media=disk3s1` and the wait
still timed out (NVRAM `missing-boot-media`). The IOResources resource match
itself does not fire on this port.

Instead, XNU's property-name literal used by IOFindBSDRoot for
`getProperty("boot-uuid")` at `0xfffffe00070d610e` is now renamed to
`boot-uuix` in `one_time_patches()`. XNU therefore ignores `/chosen/boot-uuid`
and roots via `rd=disk0s3` as before, while userspace ignition still reads the
intact DT `/chosen/boot-uuid` (the volume-group UUID). Repacked
`kernel_2712_os_pb4.img` (sha `721c4068...`) and staged.

Follow-up (`pb4`/`pb5`): pb4 renamed the kernel literal so XNU ignored
`/chosen/boot-uuid`; XNU rooted via `rd=disk0s3` again but ignition still
printed an empty `volume group uuid`. That shows ignition reads the
**IOResources `boot-uuid` value** published by XNU in the boot-uuid branch
(`IOService::publishResource("boot-uuid", uuidString)`), not the DT itself.
So pb5 keeps the original literal (the publish runs) and replaces the
`cbz x0, #4028` at `0xfffffe000a7bb3f8` with `b 0xa7bb460` (the cleanup label
that leaves `matching` and `mediaProperty` NULL): the resource is published
for ignition, and XNU falls back to `rd=disk0s3` instead of the timed-out
resource match. `kernel_2712_os_pb5.img` (sha `d46b3e1c...`) staged.

Cryptex1 graft install (2026-12-14): the Preboot volume-group directory now
holds `cryptex1/current/{os.dmg, os.dmg.root_hash, os.dmg.trustcache,
apticket.vma2macosap.im4m}` (copied in BaseSystem SU; files truncated to exact
IM4P/IM4M lengths). With those, ignition's cryptex1 sniff opens all four
objects and gets as far as loading the cryptex trust cache, then fails:

```
graft: os: opened object: name = os.dmg.trustcache, type = os hyper dmg trust cache, slot = 3
graft: os: selected im4m spec: image4 manifest
Image4: manifest evaluation: starting trust evaluation
Image4: manifest evaluation: starting signature and identity evaluation: Cryptex1|Splat
Image4: manifest evaluation: failed: -1, 17
graft: os: failed to load trust cache: 89
```

All three file SHA-384s match digests in the im4m (trcs, cssy, os.dmg), so the
inputs are correct. The manifest identity fields (BORD=0x20, CHIP=0x00fe00,
CPOD/CPRO/SDOM/augs/... ) are non-zero while the virtual boot environment's
DT chosen fields are zero. Added a one-time patch making
`environmentEvaluateManifestWithContext` (0xfffffe00099573e8) return success,
since the graft trust-cache load has no other way past the identity check on
this undecorated boot; removal criterion is real device-identity provisioning.
Packed `kernel_2712_os_pb6.img` (sha `af641504...`) and staged.

Next boot (`pb6`, manifest bypass): the Image4 manifest evaluation now
completes (aux, anti-replay, trust evaluation all successful) and control
moves to **payload** evaluation, which fails the same way for the trust-cache
payload:

```
Image4: payload evaluation: starting signature evaluation: Cryptex1|Splat
Image4: payload evaluation: payload type: 'trcs'
Image4: payload evaluation: failed: -1, 18
```

`environmentEvaluatePayloadWithContext` (0xfffffe0009957968) is patched to
return success as well (`kernel_2712_os_pb7.img`, sha `02d0a3b7...`).

### 2026-12-14: fsck panic root cause — `chflags -R 0` cleared UF_COMPRESSED

After the cryptex1 graft succeeded and launchd started, the `fsck` boot task
panicked the kernel:

```
AMFI: Launch Constraint Violation (not enforcing) ... /sbin/fsck
error attempting to exec /sbin/fsck_apfs
pid 2 exited -- no exit reason available -- (signal 0, exit 8)
panic(cpu 0 caller ...): fsck[2] exited -- no exit reason available -- (signal 0, exit status 8 )
```

This was **not** a bad copy or an fsck volume failure. In the earlier
BaseSystem SU flag experiment, `pi5_chflags.py` ran
`chflags -R 0 /Volumes/System` — where `/Volumes/System` was the OS root's
`/System` directory, not the mountpoint — on the OS root mounted at `/Volumes`.
That recursively cleared `UF_COMPRESSED` and `SF_RESTRICTED` from the OS
root's `/System` tree (494,110 entries by the pristine `7z -slt` listing).
`fsck_apfs` (and ~146k other files under `/System`) are stored with the
`com.apple.decmpfs` xattr and a `com.apple.ResourceFork`; without
`UF_COMPRESSED`, XNU's decmpfs path treats them as uncompressed, reports
inode size 0, returns no data on read, and `exec` fails with ENOEXEC. The
`fsck` wrapper prints `error attempting to exec /sbin/fsck_apfs` and exits 8.

Verified in BaseSystem SU against the card: before repair,
`ls -lO@ fsck_apfs` showed `-rwxr-xr-x@ ... 0` with `com.apple.ResourceFork
869959` and `com.apple.decmpfs 16`; `md5` was the empty-file hash. The xattr
header matched the pristine raw image byte-for-byte (`fpmc`, type 8,
uncompressed size 0x1ac7c0), so the file data was intact.

Repair (in BaseSystem SU with the OS root mounted RW): a Perl script walked
`/Volumes/os/System` with `opendir`/`readdir`/`lstat`, used
`syscall(234, path, "com.apple.decmpfs", ...)` to detect compressed files and
`syscall(34, path, flags)` (`chflags`) to set `SF_RESTRICTED` plus
`UF_COMPRESSED` for compressed files, skipping symlinks and the
`/System/Library/Templates/Data` subtree (originally largely unrestricted).
Result: `total=461668 compressed=123685 errors=0`. (A custom Mach-O helper
could not be used — AMFI rejects ad-hoc code as non-platform; `/usr/bin/perl`
is trusted and `syscall` works.) After unmount/remount:
`fsck_apfs` is 1,755,072 bytes, flags `restricted,compressed`,
MD5 `d7ace4df820956afa958bf28acd3a41d` (matches pristine raw), and executing
it prints its usage. Temporary helper files removed; OS root unmounted
cleanly. `kernel_2712_os_pb7.img` (`02d0a3b7...`) re-installed for the next
OS boot.

### 2026-12-14: `mount-phase-1` demands an Apple iSC container with xART

With fsck fixed, the OS boot (`pb7`, `02d0a3b7...`) passes fsck
(`QUICKCHECK ONLY; FILESYSTEM CLEAN`) and launchd runs `mount-phase-1`
(`/System/Library/Filesystems/apfs.fs/Contents/Resources/apfs_boot_util`).
It mounts VM (`disk3s2`), sees Preboot already mounted, ignores the missing
Update volume (`role 0xc0`, errno 93), then fails fatally at xART:

```
get_apfs_node:351: Timed out waiting for node with role 5 on 69646961-6700-11AA-AA11-00306543ECAC
mount_by_role:409: failed to get path for role 256 on iSC: No such file or directory
mount_phase_one:1924: xART volume mount failed - error 49154 (errno 2)
launchd: (mount-phase-1) <Error>: exited due to SIGABRT
... Boot task failed: mount-phase-1 - exited due to SIGABRT
panic: userspace panic: boot task failure: mount-phase-1
```

`69646961-6700-11AA-AA11-00306543ECAC` is the Apple APFS Pre-Boot (iSC)
GPT type (`sgdisk` names it `Apple APFS Pre-Boot`). macOS 27's
`apfs_boot_util` always looks up the xART (role 0x100) and iSCPreboot
volumes on that partition type; deleting DT `has-xart` no longer skips
it. Our card had no iSC partition (p5 was an empty scratch HFS+ carrier).

Fix on hardware (BaseSystem SU):
- Changed p5's GPT type to `69646961-6700-11AA-AA11-00306543ECAC`
  (`sgdisk --typecode=5:...`; verified raw GPT bytes `61 69 64 69 00 67
  aa 11 aa 11 00 30 65 43 ec ac`).
- `newfs_apfs -C /dev/rdisk0s5` created container `disk4`.
- `newfs_apfs -A -v iSCPreboot -R b /dev/rdisk4` created `disk4s1`
  (Preboot role).
- Stock `newfs_apfs -A -v xART -R x` failed with
  `newfs_apfs: not allowed to create volume with role 256`: its userspace
  `csops(pid, CS_OPS_DER_ENTITLEMENTS_BLOB=7, ...)` check did not accept
  its own `com.apple.private.apfs.xart` entitlement in this SU
  environment. A tmpfs copy of the Apple binary with only the single
  branch at VA `0x100004cb4` (`b.ne` past the role==0x100 entitlement
  block -> unconditional `b`) created `disk4s2` xART. The copy kept the
  original CodeDirectory/CDHash (page validation is already relaxed by the
  existing kernel patch); removal criterion: proper entitlement handling /
  restore Apple-signed newfs_apfs.
- Hardware role 0x200 is rejected by `newfs_apfs` on this plain container
  (`Volume role 0x200 is not supported in container`); the Big Sur archive
  notes iSC Hardware absence is tolerated.

### 2026-12-14: iSC xART works; boot reaches mount-phase-2 and Data mount

Next OS boot (`pb7` with the p5 iSC container): `mount-phase-1` now mounts
`xART` (`/dev/disk1s2` -> `/System/Volumes/xarts`) and `iSCPreboot`
(`/dev/disk1s1` -> `/System/Volumes/iSCPreboot`), reports missing iSC
Hardware (role 4 / 0x200) as tolerated, then completes. launchd proceeds
through `mount-phase-2`, mounts `Data` (`disk4s4`, role 0x40) from the
volume group, runs `enable-swap` (`swap enabled`), `init-with-data-volume`,
and starts `MobileAssetEarlyBootTask`.

That boot task spawns `/usr/libexec/cc_fips_test`, which runs the userspace
corecrypto FIPS POST. All 19 algorithm tests pass, but
`fipspost_post_integrity` fails:

```
FIPSPOST_USER: MAC generated: 39DF...
FIPSPOST_USER:   In variable: 115F...
FIPS_POST failed!
cc_fips_test[10] exited -- no exit reason available -- (exit status -2074)
panic: userspace panic: boot task failure
```

Cause: the Pure-EL1 shim rewrites arm64e instructions in place in the
userspace `libcorecrypto` pages (same reason the kernelcore corecrypto FIPS
HMAC check is patched in `malum_xlate.py`), so the module's code hash no
longer matches its Apple-signed integrity HMAC. `cc_fips_test` supports
`fips_mode` boot-arg flags (passed through to `fipspost_post`); bit `0x40`
is `--nointegrity` (skips only the HMAC check while still running the 19
algorithm self-tests). Added `fips_mode=64` to the kernel boot-args,
packed `kernel_2712_os_pb8.img` (`45657b45...`) and staged it. This is a
bring-up workaround; removal criterion is running corecrypto pages
unmodified during POST (FIPS exclusion/promotion) or patching the
userland code hash alongside the kernel one.

### 2026-12-14: Metal plugin trusted, powerd/loginwindow unblocked, GUI/framebuffer reached; USB HID pending

Brought-up status on physical Pi 5 (OS boot, `kernel_os.img`):

- **Metal plugin load fixed:** `WindowServer` was not loading
  `RavynV3DMetal.bundle` because AMFI rejected its code signature
  (`Unrecoverable CT signature issue`) after file permissions were fixed.
  Root cause was missing bundle CDHashes in the kernel TrustCache. Rebuilt
  both SU and OS images with the current bundle's two slice CDHashes
  (`fea4a39b11dc4489513846f6b6593745140c5aeb`,
  `c7bbb334b366654772deb78823033d84aadc84e5`) injected via
  `malum_pack.py --extra-cdhashes`, preserving the Ethernet net2 kext,
  boot arguments, preboot UUID and deterministic DT seed. Result:
  `AMFI` accepts the plugin, `RavynV3DMetal` loads in `WindowServer`,
  logs `V3D 7.1.7 HW 16-QPU 3D/2D ENGINE ONLINE!` and
  `Metal compositor activated.`, and `WindowServer` stays alive with the
  normal `server_loop` instead of blocking in
  `WSSystemCanCompositeWithMetal`.
- **`powerd`/`loginwindow` hang fixed with `_hw_crypt`:** With the plugin
  loaded, `powerd` blocked forever in `IOServiceOpen` on AppleKeyStore;
  `loginwindow` blocked in `IOHIDPostEvent` waiting on powerd. Cause:
  `_hw_crypt` in `AppleVPKeyStore` still waited for the absent
  `IOAESAccelerator`. Patched `_hw_crypt` (`0xfffffe00089a88e0`) with the
  clean-room corecrypto AES-256-CBC body from
  `patch_boot26_full.py`; after reboot, `powerd`, `keybagd` and
  `loginwindow` no longer block. Folded into `inject_el1_shim.py`
  (`assemble_hw_crypt`, covered by `tests/test_inject_el1_shim.py`);
  rebuilding the injected kernelcache from `vma2_arm64.img` with the current
  kext sources reproduces the flashed `vma2_arm64_e_usbfix.img` byte-for-byte
  (md5 `c2b8fde484ca9ca2af0809614f2b494c`).
- **GUI/framebuffer reached:** Seeded `AppleLanguages=[en-US]` and
  `AppleLocale=en_US` in `/Library/Preferences/.GlobalPreferences.plist`
  and root's preferences, and posted `com.apple.lca.done` to bypass a
  stuck `Language Chooser` wait in `SCNetworkSetEstablishDefaultConfiguration`.
  `SetupAssistantSpringboard`, `Setup Assistant` (PID 3519), `MenuBarAgent`,
  `WindowManager`, `WallpaperAgent` and wallpaper extensions launched;
  `WindowServer` presented frames and HDMI output came alive (gray
  gradient / Setup Assistant background). `gui/248` (setup user) exists.
- **USB dock/HID:** A USB hub (`05e3:0608`, 4 downstream ports) on xHCI1
  port 1 enumerated, along with a Logitech receiver (`046d:c53f`) and a
  Dell keyboard (`413c:2107`); both published native `IOHIDDevice`
  keyboard instances. However, shortly afterward the system stopped
  responding (serial output and Ethernet both stopped), although no panic
  string was printed. Likely suspects: hub/port disconnect teardown
  (`teardown_slot_locked` calling `IOService::terminate` under the xHCI
  lock), HID report path (`IOHIDDevice::handleReport`), or hub port
  power handling. This is the remaining blocker for a full interactive
  Setup Assistant test; `_hw_crypt` + language-seeding changes and the
  current TrustCache are still hardware-state only (EFI images patched on
  the card; source updates/commit pending).

### 2026-12-14: USB dock at boot works (hotplug not the path)

Per maintainer guidance, USB enumerates once at boot. Booting with the
USB dock connected enumerated the 4-port hub (`05e3:0608`), Logitech
receiver (`046d:c53f`) and Dell keyboard (`413c:2107`) at boot on
xHCI0 port 1; both HID keyboards were published and the system stayed
up/stable with Ethernet and framebuffer working. Earlier hotplug/replug
testing is not representative of the supported bring-up path until the
HID report and teardown paths are audited. `xhci_rp1.cpp` now defers HID
report delivery and `IOService::terminate` to outside the controller lock and
keeps bounded bring-up diagnostics; the boot-time enumeration path is what is
verified on hardware, while interactive keyboard/mouse input still needs an
on-hardware test.

### 2026-12-15: Unlocked Aqua desktop reached; Dock RGBA16Float icons still missing

With the USB boot enumeration path active, the Brew auto-login desktop was
brought up on physical HDMI (1920x1080): Golden Gate wallpaper, menu bar with
Finder menus/clock, Finder desktop volume icons, Notification Center banner,
and the Liquid Glass Dock pill with Trash all render. Two non-driver login
issues were fixed first: removed the stale per-user `MiniBuddyLaunch` /
`MiniBuddyLaunchCount` keys in `/Users/Brew/Library/Preferences/com.apple.loginwindow.plist`
(Setup Assistant was being launched on login and rendering an unsupported
heavy Metal surface), and set `autoLoginUserScreenLocked=false` (absent key
defaulted to lock-screen login) plus disabled display sleep/screensaver and
started `caffeinate`. `autoLoginUserScreenLocked` was also written to
`/Library/Preferences/com.apple.loginwindow` and confirmed via `plutil`.
`/dev/console` pmset now reports `displaysleep=0`, `sleep=0`.

- **Physical framebuffer verification:** built an ad-hoc arm64 helper
  `fb_shot` (IOAccelV3DUserClient selector 9 + memory type 0xFB00) which maps
  the live 1920x1080 framebuffer and writes a 1280x720 PPM; the captured
  physical image matches the compositor output.
- **Dock icon defect isolated:** the 20 Dock app icons are uploaded by
  WindowServer as `128x128` `RGBA16Float` (`pf=115`) textures via
  `replaceRegion`, then drawn as `TimgXhfcn_Isrc` quads at 64x64 inside the
  Dock. The CPU decoder (`ravyn_read_px_bgra_a`) produces correct Finder icon
  pixels (`/private/tmp/ravyn_dbg_icon.ppm`), but the hardware
  `RV_PIPE_2D_TEX_RGBA16F` blit produces no visible pixels in the frame.
  `MalumV3DMetal.m` now gates that hardware path behind
  `RAVYN_WS_HW_RGBA16F` (use CPU bilinear/gamma fallback by default) and adds
  missing Metal SPI implementations (`setFragmentTexture:atTextureIndex:samplerState:atSamplerIndex:`,
  `generateMipmapsForTexture:`, `setProtectionOptions:`), all compile-verified.
- **Plugin deployment blocker:** WindowServer loads the bundle from
  `/System/Library/Extensions/RavynV3DMetal.bundle` (confirmed with `lsof`),
  not `/Library/GPUBundles`. That path is on the read-only sealed system
  volume; `mount -uw /` is rejected (`Operation not permitted`), and trying
  alternate `MetalPluginName` values (including a `/Library/GPUBundles` bundle)
  makes WindowServer abort in `__WSSystemCanCompositeWithMetal_block_invoke`
  because Metal finds no device. Raw `/dev/disk*` block devices for mounted
  volumes also return `Operation not permitted` even as root. `/Library/GPUBundles`
  was restored to its original pre-experiment contents and the experimental
  `RavynV3DMetalPi5.bundle` was removed. Therefore the CPU-fallback plugin was
  built locally from the merged tree but is not deployed; the old Extensions
  copy remains the one loaded, and a BaseSystem SU session (or another verified
  signed-bundle replacement path) is required to replace it. The CPU
  `RGBA16Float` fallback and added Metal SPI methods remain unverified on
  hardware.
- **USB status on this boot:** `[RAVYN-USB]` serial log shows xHCI0/xHCI1
  online with `ports=3 ... conn=0x0`; no USB keyboard/mouse were attached
  after the last power cycle, so interactive HID testing is still pending.
- **Upstream merge and cleanup:** `origin/main` was merged into
  `fix/kpi-chained-fixups` while keeping the fork's `boot-uuid` DT property and
  upstream's compatible-override disable for `iosurface-mapper`. The
  experimental firmware `set_reboot_flags` selector (`0xFB00`) and
  `ravyn_tryboot.c` helper were dropped rather than committed. Host builds of
  the merged Metal plugin and KEXT ELF compile, but the merged tree has not
  been booted on hardware; the known-good recovery image remains on the card.

### 2026-12-15: Merged desktop + PR #16 USB; native mouse/keyboard and hot-plug verified

`wip/desktop-integration` now combines the fork's bring-up fixes with upstream
`wip/gpu-desktop` (GPU daemon client, IOMFB cursor-race fix `13551ef`, and the
26B131 desktop manifest `f88d088`) and upstream `main` (PR #3 GEM PHY fix,
PR #16 xHCI USB fix, KPI chained fixups, PSCI halt, SIP-off and keystore/xART/
AppleImage4 wait fixes). The clean-room `_hw_crypt` body stays folded into
`inject_el1_shim.py`; the fork retains its DeviceTree/root-device/boot-UUID and
Image4 workarounds. `./scripts/check.sh` passes (101 tests, EL2 builds and the
synthetic-KPI kext build).

Physical Pi 5 (8 GB, macOS 27.2.1 26B131, SD root, 6 GiB memory), built from
the real 26B131 kernelcache:

- **Desktop:** HDMI 1920x1080 reaches the Brew auto-login desktop (Golden Gate
  wallpaper, menu bar, Finder volume icons and Dock). The merged
  `RavynV3DMetal.bundle` (arm64 CDHash `63fcf0dae3638418f0b09ab195e41d0f76ff9655`,
  arm64e `594904e8f5d51b1c619219e2863b1eeca4fd3a3b`) is accepted by AMFI and
  loaded by WindowServer from `/Library/GPUBundles/RavynV3DMetal.bundle`. With
  no GPU daemon running it takes the CPU fallback path
  (`gpu daemon: open /private/tmp/malum-gpu.rep failed, errno 2`).
- **Ethernet:** RP1 GEM comes online with the firmware board MAC
  `2c:cf:67:c0:ec:66`, 1000 Mbps full duplex; the DHCP address and the
  static `en0` alias are both reachable.
- **Native USB:** PR #16's page-pool DMA teardown and hub/HID fixes replace
  the WIP `IOMemoryDescriptor::map(kIOMapInhibitCache)` alias that broke all
  enumeration. A Logitech mouse (`046d:c03e`) enumerates on xHCI1 and a Dell
  keyboard (`413c:2107`) on xHCI0; each publishes `RavynUSBHIDDevice`, matches
  `AppleUserHIDEventDriver`, and logs `first HID report`. Interactive mouse
  movement and keyboard input (Shift/Caps Lock) work on the physical display.
  Plugging in the keyboard after boot enumerates it; unplugging logs
  `HID xfer cc=4` through the bounded recoveries and force-closes the event
  driver without the `pmap_recycle_page` panic, and replug re-enumerates.
- **IOMFB:** includes upstream `13551ef` (copies the cursor at the start of
  compose and takes `g_out.lock` before updating layer/cursor state and surface
  caches); moving the mouse no longer panics the compositor. The mailbox
  wait-for-vsync request now sleeps between status polls (1 ms, 100 ms cap)
  instead of busy-polling in every swap: an idle desktop was observed at
  `WindowServer` 0.2% CPU with 22 full frames and 569 cursor-only swaps per
  10 s (`compose avg 195 us`), whereas full frames average about 4 ms.

**GPU path (malum_gpud + Metal plug-in):** with the GPU daemon binaries and
plug-in flashed in the TrustCache kernel image, the daemon loads the merged
`26B131-desk.txt` manifest (`191 specs, 214 pipelines` including the four
built-in SkyLight pipelines), warms all 214 pipelines with 0 refused, and
prewarms every pipeline with 0 failed (`145-258 ms` with the Mesa shader disk
cache populated). Draws are batched with `rwa_draw_wait(0)` and waited once
per presented frame in `rwa_finish`; `on_pass` waits before CPU texture
initialisation, and the FIFOs are published only after warming/prewarming so
the first client frame cannot mix GPU draws with unbuilt pipelines. On
hardware, `present #1` (1920x1080, 7 draws) and `present #31` (12 draws)
completed with `0 refused`, and launching TextEdit/Calculator plus moving a
TextEdit window produced no `slow draw`, `slow present`, or refusal log
entries. The shader-capture plug-in now serialises spec/constant index lines
with `os_unfair_lock`, and the manifest was refreshed from a live capture to
cover the desktop/startup pipelines that were previously refused. Capture is
still an on-demand workflow: a newly exercised application feature may ask
for a pipeline the manifest lacks and fall back on the CPU path until the
capture is merged and the daemon restarted.
