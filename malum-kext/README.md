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
| `vc_mailbox.cpp/.hpp` | **VideoCore Property Mailbox + Fan** | Firmware clock control (`V3D`, `ARM` frequency), power domains, die temperature telemetry, framebuffer allocation, and a 2 s thermal watchdog that drives the Pi 5 fan (RP1 PWM1 channel 3 on GPIO45, 50 MHz crystal clock, step curve with hysteresis) |
| `rtc_bcm2712.cpp/.hpp` | **Real-Time Clock (`IORTC`)** | Native macOS RTC backed by the DA9091 PMIC RTC through VideoCore mailbox tags: read/set epoch, alarm, and RTC battery voltage reporting |
| `apple_usb.cpp/.hpp`, `apple_usb_patches.py`, `apple_usb_dt.py` | **Apple USB stack (experimental, `--apple-usb`)** | Hands both RP1 xHCIs to Apple's own `AppleUSBXHCIPCI` through the `vma2` virtual PCIe bridge: emulated config space, INTx resolver + polled GIC pend, DWC3 host setup, RC_BAR4 DMA addressing, write-combine rings and non-coherent `IODMACommand` for data. Not yet run on hardware; see [`docs/APPLE-USB-STACK.md`](../docs/APPLE-USB-STACK.md) |
| `gen_vma2_kpi.py` / `vma2_kpi.hpp` | **KPI Linker Generator** | Automatically extracts 88 XNU KPIs and 53 IOKit vtable slot offsets directly from the user's `vma2` kernelcache |
| `build_malum_kext.py` | **Builder & Injector** | Compiles, links (`ld.lld`), verifies RX/RW bounds, and patches the single `bsd_init` entry hook |

## Building

```bash
python3 malum-kext/build_malum_kext.py \
  --kc-ref /path/to/vma2_arm64.img \
  --kc-in  /path/to/vma2_arm64_e.img \
  --kc-out /path/to/vma2_arm64_e.img
```
