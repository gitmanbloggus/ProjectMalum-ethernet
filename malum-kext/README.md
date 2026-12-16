# `malum-kext` — Clean-Room C++20 Raspberry Pi 5 (`BCM2712`) Kernel Driver Suite

`malum-kext` is a freestanding C++20 (`-ffreestanding -nostdlib -Wall -Wextra -Werror`) hardware driver suite injected into the macOS 27.2.1 XNU kernelcache, providing native IOKit drivers for Raspberry Pi 5 (`BCM2712`) peripherals.

## Hardware Drivers Included

| File | Subsystem | Capabilities |
|---|---|---|
| `v3d71_hw.cpp/.hpp` | **Broadcom VideoCore VII (`V3D 7.1.7`)** | Full `PM_GRAFX_2712` + `V3D_SMS` power-on/reset, 4 GiB flat 1-level GPU MMU (`4 KiB` PTEs, coalescing free-list VA allocator, `2,048` BOs), persistent `2 MiB` OOM tile overflow pool, **CLE** (`CT0` binning + `CT1` rendering), **TFU** (`3.17–3.43 GB/s` hardware 2D blit), **CSD** (`16-QPU`, `246.4 GFLOPS` FP32 @ 1.0 GHz, `295.5` @ 1.2 GHz), zero-copy `IOSurface` MMU import, single-syscall `SUBMIT_CL_BATCH` (up to 32 pre-sync + 4 post-sync BOs) |
| `malum_v3d_service.cpp/.hpp` | **IOKit GPU UserClient** | Exposes `IOAccelV3DUserClient` selectors `0..11` (`GET_INFO`, `CREATE_BO`, `FREE_BO`, `SUBMIT_TFU`, `SUBMIT_CL`, `SUBMIT_CSD`, `CACHE_SYNC`, `IMPORT_IOSURFACE`, `GET_FB_INFO`, `GET_FB_GPU_VA`, `SUBMIT_CL_BATCH`) with `kIOMapCopybackCache` (`0x300`) ARM64 SIMD-safe BO mappings |
| `display_bcm2712.cpp/.hpp` | **HDMI Framebuffer Display** | VideoCore Mailbox HDMI negotiation (`1920×1080×32` primary, `1024×768×32` fallback) + zero-copy GPU VA framebuffer export for hardware TFU scanout |
| `sdhci_bcm2712.cpp/.hpp` | **BCM2712 SDHCI / eMMC2** | Native `IOBlockStorageDevice` subclass driving the Pi 5 microSDXC APFS root volume (`Macintosh HD` + `Data` volume group + System Cryptex) |
| `pcie_bcm2712.cpp/.hpp` | **PCIe1 Root Complex Bring-Up** | Resets, windows, 54 MHz PHY setup, PERST# and link training for the external PCIe connector when the bootloader left it down, then BAR0 assignment; follows the BCM2712 path of Linux `pcie-brcmstb.c` (raspberrypi/linux rpi-6.12.y). Boot-arg `pi5_pcie_gen=1..3` (default 2) |
| `vc_mailbox.cpp/.hpp` | **VideoCore Property Mailbox + Fan** | Firmware clock control (`V3D`, `ARM` frequency), power domains, die temperature telemetry, framebuffer allocation, and a 1 s thermal watchdog that drives the Pi 5 fan (RP1 PWM1 channel 3 on GPIO45, 50 MHz crystal clock, step curve with hysteresis) |
| `rtc_bcm2712.cpp/.hpp` | **Real-Time Clock (`IORTC`)** | Native macOS RTC backed by the DA9091 PMIC RTC through VideoCore mailbox tags: read/set epoch, alarm, and RTC battery voltage reporting |
| `pwrbtn_bcm2712.cpp/.hpp` | **Power Button** | Polls the on-board/J2 power button (gio bank 0 pin 20, active-low, 50 ms debounce) and publishes it as a HID Consumer Control Power key (`0x0C/0x30`) so macOS treats it as a keyboard power key: holding it ~2 s shows the shut-down dialog, a short tap does nothing. The PMIC's long-press hard power-off doesn't use this pin |
| `apple_usb.cpp/.hpp`, `apple_usb_patches.py`, `apple_usb_dt.py` | **Apple USB stack (experimental, `--apple-usb`)** | Hands both RP1 xHCIs to Apple's own `AppleUSBXHCIPCI` through the `vma2` virtual PCIe bridge: emulated config space, INTx resolver + polled GIC pend, DWC3 host setup, RC_BAR4 DMA addressing, write-combine rings and non-coherent `IODMACommand` for data. Not yet run on hardware; see [`docs/APPLE-USB-STACK.md`](../docs/APPLE-USB-STACK.md) |
| `gen_vma2_kpi.py` / `vma2_kpi.hpp` | **KPI Linker Generator** | Automatically extracts 88 XNU KPIs and 53 IOKit vtable slot offsets directly from the user's `vma2` kernelcache |
| `build_malum_kext.py` | **Builder & Injector** | Compiles, links (`ld.lld`), verifies RX/RW bounds, and patches the single `bsd_init` entry hook |

## Pi 5 boot arguments

These are kext defaults. A packed image can already supply arguments such as `ravyn_sdhci_rw=1`.

| Argument | Default | Effect |
|---|---|---|
| `ravyn_pi5` | `0` | Set to `1` to run the Pi hardware stages before root discovery. |
| `pi5_arm_mhz` | `0` | ARM target in MHz. Zero selects the firmware maximum. Positive values are clamped to firmware limits. |
| `pi5_v3d_mhz` | `0` | V3D target in MHz, with the same limits and zero convention as ARM. |
| `malum_fan` | Clock dependent | `pios` through 2400 MHz ARM, `frosty` above it. Explicit modes are `pios`, `quiet`, `frosty` and `max`. |
| `malum_led` | `activity` | Pulse ACT dark on SD and NVMe requests. `steady` keeps the firmware level and `off` holds the opposite level. |
| `malum_rtc_charge` | No write | A positive decimal voltage in µV, clamped to the firmware range, or `max` for the firmware ceiling. Read the battery warning below. |
| `ravyn_sdhci_mhz` | `200` | SD bus speed limit in MHz, 1–200. Values outside this range select 200. |
| `ravyn_sdhci_rw` | `0` | Set to `1` to allow writes through the SD block device. |
| `ravyn_sdhci_no_uhs` | `0` | Set to `1` to skip the 1.8 V UHS pass and use 3.3 V. |
| `ravyn_sdhci_no_dma` | `0` | Set to `1` to use programmed I/O for SD transfers. |
| `ravyn_gpt_repair` | `0` | **Writes SD sectors 0 and 1** independently of `ravyn_sdhci_rw`. Set to `1` only for recovery of missing protective MBR and primary GPT signatures using a valid backup header. |
| `pi5_pcie_gen` | `2` | PCIe generation 1–3 for NVMe link training when PCIe1 is down. |
| `malum_usb` | Malum xHCI | `apple` leaves the controllers to AppleUSBXHCIPCI. Requires the [Apple USB build and device tree](../docs/APPLE-USB-STACK.md). |
| `malum_iomfb_old` | `0` | Set to `1` to use the older framebuffer user client. |
| `malum_iomfb_blank` | `0` | Set to `1` to blank the display on a framebuffer power-off request. |
| `malum_iomfb_linear` | `0` | Set to `1` to convert linear half-float pixels to sRGB on scanout. |

**RTC charging requires a compatible rechargeable cell.** Check the cell's rated charge voltage first.
The firmware maximum can exceed it. Never charge a primary cell or use a lithium-ion cell.
See [Raspberry Pi RTC guidance](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#real-time-clock-rtc).
Omitting the argument leaves the firmware setting untouched. Check `RTCChargeMicrovolts` with `ioreg -r -l -n RavynPi5RTC`.

Use `ioreg -r -l -n RavynPi5Status` for boot results and watchdog samples. The raw firmware
`ThrottleFlags` word includes history in bits 16–19. `ThrottleStickyFlags` keeps the four conditions
in bits 0–3 for the rest of the boot. They represent under-voltage, ARM capping, throttling and the
soft temperature limit, respectively. A zero validity flag means the most recent read failed.

## Building

```bash
python3 malum-kext/build_malum_kext.py \
  --kc-ref /path/to/vma2_arm64.img \
  --kc-in  /path/to/vma2_arm64_e.img \
  --kc-out /path/to/vma2_arm64_e.img
```
