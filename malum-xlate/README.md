# `malum-xlate` — Pure-EL1 Apple Silicon → ARMv8.2-A Binary Translator & Boot Shim

`malum-xlate` statically translates a stock Apple Silicon (`arm64e`, `vma2`) macOS 27.2.1 XNU kernelcache so it runs **bare-metal at EL1 on standard ARMv8.2-A Cortex-A76 silicon** (Raspberry Pi 5 / `BCM2712`) with **zero Stage-2 virtualization (`HCR_EL2.VM = 0`)** and **zero runtime hypervisor trap overhead**.

## Key Components

| File | Role |
|---|---|
| `malum_xlate.py` | Static ARM64e kernelcache translator: neutralizes Apple-proprietary PAC / APRR / SPRR / GXF / AIC instructions and maps Apple `vma2` assumptions onto standard ARMv8.2-A EL1 |
| `malum_el1_shim.c` | Bare-metal EL1/EL2 boot trampoline, Apple `boot_args` constructor, BCM2712 GIC-400 + PL011 UART + generic timer handoff, and TrustCache v2 staging |
| `inject_el1_shim.py` | Injects the EL1 shim and platform patches cleanly into the translated kernelcache |
| `malum_el2.S` / `malum_el2.c` | Minimal EL2 → EL1 drop stub (`HCR_EL2.VM = 0` — strictly disables Stage-2 translation!) |
| `malum_pack.py` | Packs the DeviceTree (`DT`), TrustCache v2 (`18,870` entries), and translated `vma2` Mach-O into a single Pi 5 netboot/SD `kernel_2712.img` |
| `malum_audit.py` | Verifies zero untranslated Apple-proprietary encodings, valid branch fixups, and TrustCache sorting |
| `extract_ipsw.py` | Extracts the `vma2` kernelcache, DeviceTree and TrustCaches (optionally OS/Cryptex images) from a local IPSW into the default `build/` paths the other tools read |
| `appledt.py` / `nvram.py` | Apple flattened DeviceTree reader/writer and empty CHRP NVRAM bank builder used by `malum_pack.py` (`python3 malum-xlate/appledt.py DT.bin` dumps a DeviceTree) |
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

## Architectural Guarantees

- **Pure EL1 execution:** `HCR_EL2.VM = 0` — macOS owns the MMU, page tables, exceptions, and physical RAM directly at native Cortex-A76 clock speed.
- **No Apple binaries distributed:** All scripts operate on a legally obtained macOS 27.2.1 IPSW / `vma2` kernelcache supplied by the user.
- **Clean-room KPI resolution:** Works hand-in-hand with [`malum-kext`](../malum-kext/) so every kernel hook is resolved dynamically from the target kernelcache symbol/Mach-O layout.
