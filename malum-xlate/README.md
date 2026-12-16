# `malum-xlate` — Pure-EL1 Apple Silicon → ARMv8.2-A Binary Translator & Boot Shim

`malum-xlate` statically translates a stock Apple Silicon (`arm64e`, `vma2`) macOS 27.2.1 XNU kernelcache so it runs **bare-metal at EL1 on standard ARMv8.2-A Cortex-A76 silicon** (Raspberry Pi 5 / `BCM2712`) with **zero Stage-2 virtualization (`HCR_EL2.VM = 0`)** and **zero runtime hypervisor trap overhead**.

## Key Components

| File | Role |
|---|---|
| `malum_xlate.py` | Static ARM64e kernelcache translator: neutralizes Apple-proprietary PAC / APRR / SPRR / GXF / AIC instructions and maps Apple `vma2` assumptions onto standard ARMv8.2-A EL1 |
| `malum_el1_shim.c` | Bare-metal EL1/EL2 boot trampoline, Apple `boot_args` constructor, BCM2712 GIC-400 + PL011 UART + generic timer handoff, and TrustCache v2 staging |
| `inject_el1_shim.py` | Injects the EL1 shim and platform patches cleanly into the translated kernelcache |
| `malum_el2.S` / `malum_el2.c` | Minimal EL2 → EL1 drop stub (`HCR_EL2.VM = 0` — strictly disables Stage-2 translation!) |
| `malum_pack.py` | Packs the DeviceTree (`DT`), TrustCache v2 (`18,870` entries), and translated `vma2` Mach-O into a single Pi 5 netboot/SD `kernel_2712.img`; names the machine "Raspberry Pi 5" with chip "Broadcom BCM2712" in About This Mac (`hw.model` stays `VirtualMac2,1`) |
| `malum_audit.py` | Verifies zero untranslated Apple-proprietary encodings, valid branch fixups, and TrustCache sorting |
| `extract_ipsw.py` | Extracts the `vma2` kernelcache, DeviceTree and TrustCaches (optionally OS/Cryptex images) from a local IPSW into the default `build/` paths the other tools read |
| `appledt.py` / `nvram.py` | Apple flattened DeviceTree reader/writer and empty CHRP NVRAM bank builder used by `malum_pack.py` (`python3 malum-xlate/appledt.py DT.bin` dumps a DeviceTree) |
| `build_nvme_image.py` / `gpt.py` | Builds the NVMe disk image on a Mac (see below); `gpt.py` appends the iSC partition to its GPT |
| `tryboot.txt` | Bootloader config used instead of `config.txt` for one `tryboot` reboot; boots `malum/kernel_2712.img` |
| `config.pi5.txt` | Raspberry Pi 5 EEPROM/firmware configuration (`arm_64bit=1`, PCIe Gen 3, UART, VideoCore HDMI) |

## Preparing the kernelcache from a local IPSW

Requires Python 3.10+. Run from the repository root.

1. Extract the `vma2` inputs (macOS, or Linux with `liblzfse1` installed):

   ```bash
   python3 malum-xlate/extract_ipsw.py /path/to/UniversalMac_27.2.1_26B131_Restore.ipsw
   ```

   This writes `build/downloads/macos27-27.2.1-26B131/` (kernelcache Mach-O, `DeviceTree.vma2macosap.bin`),
   `build/macos27-rootfs/*.trustcache` and `build/work/vma2_raw.img`, and refuses a kernelcache whose
   `__TEXT_EXEC` does not match `malum_xlate.py`. Add `--ramdisk` to also write the restore ramdisk as
   `build/work/ramdisk_gpt.raw` (GPT + APFS), `--images` for the OS/Cryptex/ramdisk images (~20 GB)
   and `--decrypt` to decrypt the `.aea` ones (needs network and `liblzfse`; `brew install lzfse` on macOS).

2. Translate and inject the EL1 shim (needs `aarch64-linux-gnu-gcc`, `-objdump`, `-nm` and `-objcopy`;
   on Raspberry Pi OS: `sudo apt install gcc binutils`):

   ```bash
   python3 malum-xlate/malum_xlate.py        # build/work/vma2_raw.img -> vma2_arm64.img
   python3 malum-xlate/inject_el1_shim.py    # vma2_arm64.img -> vma2_arm64_e.img
   ```

3. Build and inject the Pi 5 driver suite (needs `clang`, `ld.lld` and `llvm-objcopy`;
   on Raspberry Pi OS: `sudo apt install clang lld llvm`):

   ```bash
   python3 malum-kext/build_malum_kext.py    # rewrites vma2_arm64_e.img in place
   ```

4. Pack `build/work/kernel_2712_macos27.img`:

   ```bash
   python3 malum-xlate/malum_pack.py --trustcaches "$(ls build/macos27-rootfs/*.trustcache | paste -sd, -)"
   ```

## Booting from Raspberry Pi OS with tryboot

Raspberry Pi OS stays the default. After `sudo reboot '0 tryboot'` the bootloader reads `tryboot.txt` instead of
`config.txt` once; a power cycle returns to Pi OS.

1. Connect a serial adapter at 115200 8N1 to XNU's console. By default that is RP1 UART0 on the
   40-pin header: GPIO14/TXD (pin 8) to adapter RX, GPIO15/RXD (pin 10) to adapter TX, GND (pin 6); with a
   Raspberry Pi Debug Probe's UART port: yellow to pin 8, orange to pin 10, black to pin 6. If a HAT covers
   the header, pack with `--console debug` and plug the Debug Probe's 3-pin JST cable into the J14 debug
   UART instead (it needs `BOOT_UART=1` in the bootloader config; check with `rpi-eeprom-config`).

2. Install the image and `tryboot.txt`:

   ```bash
   sudo mkdir -p /boot/firmware/malum
   sudo cp build/work/kernel_2712_macos27.img /boot/firmware/malum/kernel_2712.img
   sudo cp malum-xlate/tryboot.txt /boot/firmware/tryboot.txt
   ```

3. Boot it once: `sudo reboot '0 tryboot'`. Power-cycle to return to Raspberry Pi OS.

Without a root filesystem, a successful boot ends with XNU waiting for its root device.

To boot the restore ramdisk instead (single-user shell on the serial console), pack with
`--with-ramdisk --trustcache build/macos27-rootfs/<ramdisk>.dmg.trustcache` (the path `extract_ipsw.py --ramdisk`
prints), copy `build/work/ramdisk_gpt.raw` to `/boot/firmware/malum/`, and add this line to `/boot/firmware/tryboot.txt`
so the firmware loads it where the packed loader expects it:

```
initramfs ramdisk_gpt.raw 0x08000000
```

If the ramdisk doesn't mount, add `--el2-ramdisk-check`: the EL2 stub then checks the APFS superblock's
Fletcher-64 at the firmware's load address and after its copy, and prints where they first differ.

## Full macOS on the NVMe SSD

On your Mac (needs Xcode's command line tools, `brew install lzfse` and Python's `cryptography` for `--decrypt`):

```bash
python3 malum-xlate/extract_ipsw.py /path/to/UniversalMac_27.2.1_26B131_Restore.ipsw --images --decrypt
sudo python3 malum-xlate/build_nvme_image.py --root-ssh-key ~/.ssh/id_ed25519.pub --ip 10.0.2.250/24 --hostname malum --timezone America/Chicago
gzip -1 -c build/work/malum-nvme.img | ssh PI 'gunzip -c | sudo dd of=/dev/nvme0n1 bs=4M conv=fsync status=progress'
scp build/work/apfs_grow build/work/apfs_grow_xart PI:ProjectMalum/build/work/
```

`build_nvme_image.py` writes `build/work/malum-nvme.img` (48 GB sparse): the OS image's APFS container with
Data, Preboot and VM volumes added, and the SystemOS and AppOS cryptexes in `Preboot/Cryptexes/{OS,App}`. It also:

- adds a 2 GiB iSC container (iSCPreboot, xART, Hardware); without one, `apfs_boot_util` aborts mount-phase-1
  and launchd panics. The two containers come up as `disk2` and `disk3` in either order from boot to boot,
  so the commands below select root by role with `--root-dev system` instead of by disk number.
- seeds Data from the System volume's Data template and volume-groups System and Data with `apfs_grow`
  (built from `apfs_grow.c`), because diskutil can't group the restore image's System volume. XNU then
  firmlinks `/private/var`, `/Users` etc. into Data.
- replaces `/usr/libexec/cc_fips_test` with `/usr/bin/true`: its integrity self-test fails because Malum
  rewrites PAC instructions in user code pages, and launchd panics on that.
- disables WindowServer and DumpPanic, which crash-loop until the GPU bundle is installed.
- with `--root-ssh-key`, enables sshd with that key for root and `UsePAM no` (sshd drops the connection in
  PAM's account stage here).
- adds a LaunchDaemon (`local.malum.netsetup`) that runs `networksetup -detectnewhardware` at boot, which
  creates the Ethernet service so en0 gets a DHCP lease, and with `--hostname` sets the computer, Bonjour
  and host names (otherwise macOS calls itself `Apple-Virtual-Machine-1`), and with `--timezone` the time
  zone (otherwise Pacific).
- with `--ip`, adds a LaunchDaemon (`local.malum.en0`) that also sets that static address on en0, so SSH
  has a fixed address alongside the DHCP one.
- builds and installs `apfs_grow` and `apfs_grow_xart` (the second claims `com.apple.private.apfs.xart`) to
  `/usr/libexec`. `newfs_apfs` can't create the xART volume with its role (role 256 needs that entitlement),
  so the volume is created role-less and the role is set once on the Pi (below).

The xART role needs the Pi's kernel, so the first boot is a single-user pass. On the Pi, pack with `-s` and
both tools' CDHashes:

```bash
python3 malum-xlate/malum_pack.py --trustcaches "$(ls build/macos27-rootfs/*.trustcache | paste -sd, -)" \
  --extra-bins build/work/apfs_grow,build/work/apfs_grow_xart --root-dev system \
  --extra-args "ravyn_pi5=1 pi5_pcie_gen=3 -s"
sudo cp build/work/kernel_2712_macos27.img /boot/firmware/malum/kernel_2712.img
sudo reboot '0 tryboot'
```

At the single-user `root#` prompt, check `mount` for which of `disk2`/`disk3` is the iSC container, set the xART role (and group System+Data if the build said it couldn't),
then reboot. `mount-phase-1`'s abort is non-fatal in single-user, so this pass reaches the prompt:

```bash
/usr/libexec/apfs_grow_xart setrole disk2s1 1 256
# only if build_nvme_image.py reported System and Data are NOT volume-grouped:
/usr/libexec/apfs_grow vgadd disk3s1 0 1
reboot
```

Then repack without `-s` and boot; `ssh root@10.0.2.250` comes up on its own:

```bash
python3 malum-xlate/malum_pack.py --trustcaches "$(ls build/macos27-rootfs/*.trustcache | paste -sd, -)" \
  --extra-bins build/work/apfs_grow,build/work/apfs_grow_xart --root-dev system \
  --extra-args "ravyn_pi5=1 pi5_pcie_gen=3"
sudo cp build/work/kernel_2712_macos27.img /boot/firmware/malum/kernel_2712.img
sudo reboot '0 tryboot'
```


## Architectural Guarantees

- **Pure EL1 execution:** `HCR_EL2.VM = 0` — macOS owns the MMU, page tables, exceptions, and physical RAM directly at native Cortex-A76 clock speed.
- **No Apple binaries distributed:** All scripts operate on a legally obtained macOS 27.2.1 IPSW / `vma2` kernelcache supplied by the user.
- **Clean-room KPI resolution:** Works hand-in-hand with [`malum-kext`](../malum-kext/) so every kernel hook is resolved dynamically from the target kernelcache symbol/Mach-O layout.
