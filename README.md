<div align="center">

# Project Malum

**Bare-Metal Apple Silicon macOS on Non-Apple ARM64 Hardware.**

*Stock macOS 27.2.1 (Golden Gate, `26B131`) booting at pure EL1 (`HCR_EL2.VM = 0`) on Raspberry Pi 5 (`BCM2712`) — zero Stage-2 virtualization, clean-room C++20 kernel drivers, and true hardware Broadcom VideoCore VII (`V3D 7.1.7`, 16-QPU @ 1.0–1.2 GHz) Metal GPU acceleration.*

[![Status](https://img.shields.io/badge/status-WIP%20Research%20Milestone-orange?style=for-the-badge)](ROADMAP.md)
[![Target](https://img.shields.io/badge/macOS-27.2.1%20Golden%20Gate%20(26B131)-blue?style=for-the-badge)](docs/MACOS-27-PI5-PORTING-GUIDE.md)
[![Silicon](https://img.shields.io/badge/hardware-Raspberry%20Pi%205%20BCM2712-c51a4a?style=for-the-badge)](malum-kext/README.md)
[![GPU](https://img.shields.io/badge/GPU-VideoCore%20VII%20V3D%207.1.7%2016--QPU-7c3aed?style=for-the-badge)](malum-metal/README.md)
[![Hypervisor](https://img.shields.io/badge/Stage--2%20VM-NONE%20(Pure%20EL1)-16a34a?style=for-the-badge)](malum-xlate/README.md)

[Source](https://github.com/Cam396/ProjectMalum) · [Roadmap](ROADMAP.md) · [Sponsor](https://github.com/sponsors/Cam396)

</div>

---

> [!WARNING]
> **Active Work in Progress (WIP):** Stock Apple **macOS 27.2.1 (`26B131`)** boots bare-metal on a physical **4-core Raspberry Pi 5 (8 GB)** to an Aqua desktop (`WindowServer` + `Finder` + `Dock` + `WallpaperAgent`) with **live hardware VideoCore VII 16-QPU 3D/2D/Compute acceleration** (`0` observed crashes and `0` unimplemented Metal selector traps in the captured desktop/benchmark runs). However, Project Malum is **not yet a daily-driver OS** and has **not yet undergone a full security audit** (see [`SECURITY.md`](SECURITY.md)): PCIe NVMe boot, HDMI audio, NTP time sync, and on-device runtime `malum-air2v3d` compilation for arbitrary third-party `.metallib` binaries are still actively in progress. See **[ROADMAP.md](ROADMAP.md)** and **[docs/EXECUTION-LEDGER.md](docs/EXECUTION-LEDGER.md)**.

> [!IMPORTANT]
> **Use a proper Pi 5 power supply** (the official 27 W USB-C PSU or better). On a weak supply, such as a PC USB port, the firmware caps the CPU at 1.0 GHz and runs the V3D GPU at about half speed. macOS still boots, but everything is far slower.

> [!NOTE]
> **Known gap:** `malum-xlate/malum_pack.py` imports `appledt` and `nvram`, but those two modules are not in the repository yet, so it fails with `ModuleNotFoundError` from a fresh clone. A reproducible install guide is in progress.

---

## Where things stand (December 15, 2026)

### New on `main`

- **Desktop over native HDMI.** The kext publishes the display through Apple's own
  `IOMobileFramebufferLegacy` (`malum-kext/iomfb_pi5.cpp`), so WindowServer drives the scanout the same way it
  does on a Mac: 1080p from the monitor's EDID at 60 Hz.
- **Live GPU path (experimental).** The WindowServer Metal plug-in hands its work to `malum_gpud`, which runs
  WindowServer's pipelines on Mesa's Gallium V3D driver through `libdrm-xnu`
  (`malum-metal/rwa`, `malum-metal/drm-xnu`). It uses the MIT-licensed HakiOS AIR library as ported to Mesa by
  DarwinTV. It draws real desktop frames, but it is not complete; see the known issues below.
- **Wi-Fi (experimental).** CYW43455 over BCM2712 SDIO2: firmware boot, scan, a WPA2-PSK join through a small
  user-space supplicant (`malum-kext/tools/malum-wifi.c`), and data over `en1`. Throughput is about 2 MB/s so far.
- **Apple's own USB stack (opt-in).** Build with `build_malum_kext.py --apple-usb` and boot with
  `malum_usb=apple`, and Apple's `AppleUSBXHCIPCI` drives the RP1 USB controllers instead of our driver, so
  devices go through the same drivers as on a real Mac. So far it has only been tested with a full-speed
  keyboard and mouse. Our own xHCI driver stays the default until storage, hubs and USB 3 are tested. See
  [`docs/APPLE-USB-STACK.md`](docs/APPLE-USB-STACK.md).
- **RTC floor** for boards without the RTC battery, so the clock never starts in 1970.

### Known issues

- **Glass and blur materials** (menu bar and Dock backgrounds, popovers) draw in the wrong place or not at all
  on the GPU path. The wallpaper can come out black, and stray pieces of menus and windows can be left on screen.
- **RGBA16Float (pixel format 115) textures**, which include the Dock icons, have been reported to draw invisible
  on the GPU path in some builds. These surfaces already hold sRGB-encoded values, so no path should encode
  them a second time.
- **An "XProtect is damaged" alert** appears on the desktop. It's safe to dismiss.
- **The first boot after setup is slow on an SD card** (Spotlight indexing a fresh volume, caches being built).
  Later boots are much faster, and `sudo mdutil -a -i off` helps.
- **Setup Assistant can keep launching over a black screen** if something still tells it setup isn't finished.
  Clearing that is what got @gitmanbloggus to the desktop; see
  [issue #1](https://github.com/Cam396/ProjectMalum/issues/1).

### For contributors: DMA and caches

On this kernel, every cache maintenance routine is a no-op, because Apple silicon DMA is coherent:
- `flush_dcache` is `dsb sy; ret`, and `IOFlushProcessorCache` calls it.
- `IOMemoryDescriptor::performOperation` treats the incoherent-IO flush and store operations as a bare `dsb`.

BCM2712 PCIe is not coherent, so any driver that DMAs on the Pi has to clean and invalidate its own buffers
with `dc civac` (see `dcache_maintain` in `malum-kext/apple_usb.cpp`). This one issue was the whole reason
Apple's USB stack failed to enumerate devices.

---

## Live on Physical Raspberry Pi 5 Silicon

### 1. Stock macOS 27.2.1 Aqua Desktop (`WindowServer` + `Finder` + `Dock` + `WallpaperAgent`)

![Project Malum — macOS 27.2.1 Aqua Desktop live on bare-metal Raspberry Pi 5](docs/assets/pi5-macos27-desktop.png)

*Captured directly from `WindowServer`'s `1920×1080` Metal swapchain on physical Raspberry Pi 5 (`BCM2712`): native 4K Golden Gate sunset wallpaper rendered by Apple's `WallpaperAgent` + `WallpaperImageExtension`, transparent Menu Bar (` Finder File Edit View Go Window Help … Search ControlCenter Clock`), 20 crisp macOS 27 Dock icons + Trash inside a frosted Liquid Glass pill blurring the live wallpaper, NotificationCenter banner, and Finder volume icons with Plane-1 anti-aliased shadows. **0 crashes · 0 unimplemented Metal selector traps in capture run.***

### 2. True Hardware VideoCore VII (`V3D 7.1.7`) 16-QPU Metal 3D Rendering

![Project Malum — Hardware VideoCore VII 16-QPU Metal 3D Render on macOS 27.2.1](docs/assets/malum-v3d-3d-hw.png)

*Rendered live on physical Broadcom VideoCore VII (`V3D 7.1.7`, 16 QPUs @ 1.0 GHz) through native macOS `Metal.framework` (`malum-metal` → `IOAccelV3DUserClient` → `CT0` Tile Binner + `CT1` Tile Renderer): real Blinn-Phong specular lighting, zero-copy hardware `INDEXED_PRIM_LIST` + VCM vertex caching, hardware TFU 5-level UIF mipmaps + 16× anisotropic TMU trilinear filtering, hardware 32-bit float Z-buffer occlusion, hardware backface culling, and 5-tap frosted Liquid Glass HUD.*

---

## Why *Project Malum*?

*Malum* is Latin for **apple** (and the *forbidden fruit*). What began inside a ravynOS bring-up lab evolved into a clean-room systems architecture capable of booting **unmodified Apple Silicon macOS userspace and XNU** directly on commodity ARMv8.2-A silicon without a hypervisor:

- **Zero Stage-2 Virtualization (`HCR_EL2.VM = 0`):** Every instruction of XNU and macOS userspace executes natively at **EL1 / EL0** on the Raspberry Pi 5's four Cortex-A76 cores. No KVM, no microvisor, no trap-and-emulate slowdown.
- **Static `arm64e` → ARMv8.2-A Binary Translation (`malum-xlate`):** Neutralizes Apple-proprietary PAC / APRR / SPRR / GXF / AIC instructions ahead of time and binds Apple's `vma2` kernelcache cleanly onto standard GIC-400, PL011 UART, and ARM Generic Timers.
- **Clean-Room C++20 BCM2712 + RP1 Kernel Drivers (`malum-kext`):** Freestanding C++20 drivers (`-Werror`) for Raspberry Pi 5's **UHS-I SDR104 200 MHz ADMA2-64 SDHCI** (`82–83 MiB/s` APFS root), **RP1 Cadence GEM Gigabit Ethernet (`en0`)** (`920.5 Mbps` RX / `864.9 Mbps` TX, `127.8 µs` p50 TCP RTT, `0.00%` loss / `0` retransmits, HW TX/RX CSUM), **RP1 Synopsys DWC3 / USB 3.0 xHCI0 & xHCI1** (native `IOHIDDevice` USB keyboard/mouse HID), **Double-Buffered 60 Hz VSync HDMI Display** (vectorized 64-bit scanout), VideoCore Mailbox, a native `IORTC` real-time clock (DA9091 PMIC via the mailbox), temperature-driven fan control (RP1 PWM), and full **Broadcom VideoCore VII (`V3D 7.1.7`)** GPU hardware (4 GiB MMU, 2,048 BOs, zero-copy `IOSurface` import, CLE/TFU/CSD engines).
- **Native Hardware Metal Stack (`malum-metal` + `malum-air2v3d`):** Universal `arm64`/`arm64e` `Metal.framework` GPU plugin submitting Mesa-compiled 16-QPU SIMD16 shaders directly to VideoCore VII silicon, alongside our Apple Metal AIR → Mesa NIR → V3D 7.1.7 compiler (`33/33` stock Apple `SkyLight` shaders compiled at 4× occupancy, 0 spills).

---

## Architecture Overview

```text
┌────────────────────────────────────────────────────────────────────────────┐
│  Stock Apple macOS 27.2.1 (26B131) Userspace (Unmodified APFS + Cryptex)   │
│  launchd · WindowServer · Finder · Dock · WallpaperAgent · Metal Apps      │
├────────────────────────────────────────────────────────────────────────────┤
│  malum-metal (Native Metal.framework GPU Plugin — Universal arm64/arm64e)  │
│  • Bit-exact V3D 7.1.7 CLE (CT0 Binner + CT1 Renderer) & CSD Compute       │
│  • 32 Mesa-compiled 16-QPU shaders (3D Lit/TMU, BGRA8, RGBA16F, XR10, A8,      │
│    5-tap Liquid Glass, CSD SAXPY/Fill) + Zero-Copy IOSurface MMU Import    │
│  • malum-air2v3d: Apple Metal AIR (LLVM) -> Mesa NIR -> V3D 7.1.7 QPU      │
├────────────────────────────────────────────────────────────────────────────┤
│  Translated macOS 27.2.1 XNU Kernelcache (malum-xlate — Pure EL1)          │
│  • HCR_EL2.VM = 0 (Zero Stage-2 VM) · 4-Core Cortex-A76 SMP · Native APFS  │
├────────────────────────────────────────────────────────────────────────────┤
│  malum-kext (Clean-Room C++20 BCM2712 Kernel Drivers, -Werror)             │
│  • V3D 7.1.7 HAL (4 GiB MMU, CLE, TFU 3.4 GB/s, CSD 295 GFLOPS, OOM Pool)  │
│  • SDHCI SDR104 (83 MiB/s) · RP1 GbE en0 (920 Mbps) · RP1 USB3 xHCI · HDMI │
│  • DA9091 PMIC RTC (IORTC) · RP1 PWM fan control · Mailbox thermal watchdog│
├────────────────────────────────────────────────────────────────────────────┤
│  Physical Hardware: Raspberry Pi 5 (BCM2712 · 4x Cortex-A76 · V3D 7.1.7)   │
└────────────────────────────────────────────────────────────────────────────┘
```

---

## Verified Silicon Telemetry (Physical Raspberry Pi 5, `BCM2712`)

| Subsystem | Measurement | Notes |
|---|---|---|
| **CPU Execution** | **4-Core Cortex-A76 SMP, XNU at EL1** | `HCR_EL2.VM = 0` (no Stage-2); a ~8 KiB EL2 stub traps WFI/WFE, SMC/HVC (PSCI) and implementation-defined sysregs, and relays vIRQs |
| **CPU Clock** | **2.4 GHz stock · 3.1 GHz overclocked, sustained** | Overclock: `arm_freq=3100`, `over_voltage_delta=60000`, large tower cooler + kext fan control, full-power PSU. Firmware measures 3100 MHz and the EL2 PMU sees ~3.07–3.10 GHz under macOS (Dec 14) |
| **V3D 7.1.7 Hardware** | **`HUB_ID0=0x42554856`, 16 QPUs @ 1.0 GHz (1.2 GHz overclocked)** | 4 GiB flat GPU MMU (`2,048` BOs), `2 MiB` persistent OOM tile pool |
| **Hardware TFU Blit** | **`3,170 – 3,435 MB/s`** | Real hardware DMA blit verified at every boot |
| **Hardware CSD Compute** | **`246.4 GFLOPS` FP32 @ 1.0 GHz · `295.5 GFLOPS` @ 1.2 GHz** | Boot self-test, Dec 14, full-power PSU. The earlier `123.2 GFLOPS` figure and its `472–475 µs` SAXPY were measured on an under-powered supply with the GPU at about half speed. `cs_saxpy_f32` is bit-exact (`errs=0/262,144`) |
| **Real-Time Clock** | **Native `IORTC` on the DA9091 PMIC RTC** | Reads/writes the RTC through VideoCore mailbox tags; publishes battery voltages. Without the optional RTC battery the clock resets when power is removed |
| **Fan Control** | **RP1 PWM1 ch3 (GPIO45), boot-selectable modes** | `malum_fan=frosty` (hold 45 °C, 40% floor), `quiet` (hold 60 °C), `pios` (Raspberry Pi OS curve) or `max`; default is frosty when overclocked, else pios. Overclocked boots lock the fan at 100% from 68 °C until 60 °C; a stalled fan or failed temperature reads also force 100%. Polled every 1 s by the thermal watchdog, logic host-tested (`tests/test_fan_control.py`) |
| **Hardware 3D Metal (Indexed + TMU 16× Aniso)** | **`226.3 FPS` (`314.5 HW-FPS`) @ `720p` · `115.8 FPS` (`139.0 HW-FPS`) @ `1080p`** | 3,276 tris/f, HW `INDEXED_PRIM_LIST` + VCM cache, TFU 5-level UIF mipmaps + 67-insn TMU trilinear/16× aniso, 32-bit HW Z-buffer, Liquid Glass HUD (`clJobs=+180`, `tfuJobs=+1`, `csdJobs=+1`, `37.8°C`) |
| **Shader Compiler** | **`33 / 33` (100%) stock `SkyLight` shaders** | `malum-air2v3d` -> V3D 7.1.7 QPU, 4× thread occupancy, 0 spills |
| **Hardware Aqua Desktop** | **`0` crashes · `0` stub traps in capture run (`sel=8` + `sel=11` HW)** | Live 16-QPU composited 4K Golden Gate wallpaper, 20 `RGBA16F`→sRGB Dock icons, 2-plane `XR10` Finder volumes, `A8` Menu Bar glyphs & Liquid Glass (Boot 65) |
| **SDHCI Storage (SDR104)** | **`82 – 83 MiB/s`** | BCM2712 SDHCI, 200 MHz + `CMD19` tuning + 64-bit ADMA2 `512 KiB` + Auto-`CMD23` APFS root reads (Boots 66–75) |
| **RP1 Gigabit Ethernet (`en0`)** | **`920.5 Mbps` RX · `864.9 Mbps` TX · `127.8 µs` p50 RTT** | Cadence GEM (`BCM54213PE PHY@1`), 512/512 uncached rings, `RC_BAR4` 64 GiB DMA, HW TX/RX CSUM, `0.000%` loss / `0` retransmits over `134.3 MB` / `117,233` pkts (Boot 74) |
| **IPC / Spinlock Latency** | **`17.2 µs/rt` pipe ping-pong (`32.6×` faster)** | EL2 `WFE` fast-path (`0 µs` EL0/IRQ-enabled, `5 µs` EL1 IRQ-masked cap) vs `560.8 µs/rt` baseline (Boot 74) |
| **RP1 USB 3.0 & VSync HDMI** | **`xHCI0` + `xHCI1` online · 60 Hz double-buffered VSync** | Synopsys DWC3 (`ports=3+3`, `slots=16`) + native `IOHIDDevice`; 2× virtual-height `vc_mailbox` VSync scanout (Boot 75) |

*Measurements captured on physical Raspberry Pi 5 (8 GB, `BCM2712` 4× Cortex-A76, `V3D 7.1.7` @ 1.0 GHz unless a row says otherwise) running macOS 27.2.1 (`26B131`). Some older rows may have been taken on an under-powered supply (as the old CSD figure was), so treat them as lower bounds. Performance figures reflect the specified workloads and hardware configuration rather than general third-party macOS app parity.*

---

## Host Verification & Engineering Standards

Host and CI verification run cleanly on Linux **without proprietary Apple binaries**:

```bash
./scripts/check.sh
```

`scripts/check.sh` runs repository hygiene/binary checks (`scripts/audit_repo.py`), `git diff --check`, 16 deterministic host unit tests (`tests/`), freestanding AArch64 `-Wall -Wextra -Werror` builds of `malum-xlate/malum_el2.{S,c}` (Pi 5 & QEMU), and freestanding C++20 `-Wall -Wextra -Werror` cross-compilation of all 8 drivers in `malum-kext/` via `--synthetic-kpi`. Optional `malum-air2v3d` CTest runs automatically when `MESA_BUILD_DIR` is set.

- **[`AGENTS.md`](AGENTS.md)** — Repository-wide engineering, correctness, safety, and review standards
- **[`CONTRIBUTING.md`](CONTRIBUTING.md)** — Setup, build checks, coding standards, and pull request workflow
- **[`SECURITY.md`](SECURITY.md)** — Threat model, trust boundaries, and vulnerability reporting
- **[`docs/EXECUTION-LEDGER.md`](docs/EXECUTION-LEDGER.md)** — Verified milestones, evidence boundaries, backlog, and ADRs

---

## Repository Structure

| Module | Description |
|---|---|
| **[`malum-xlate/`](malum-xlate/README.md)** | Pure-EL1 Apple Silicon (`arm64e`) → ARMv8.2-A static binary translator, EL1/EL2 boot trampoline, TrustCache v2 & `kernel_2712.img` packer |
| **[`malum-kext/`](malum-kext/README.md)** | Clean-room C++20 BCM2712 + RP1 driver suite (`V3D 7.1.7` HAL, `IOAccelV3DUserClient`, `SDHCI SDR104 ADMA2-64`, `RP1 Gigabit Eth en0`, `RP1 USB 3.0 xHCI + IOHIDDevice`, `60 Hz VSync HDMI`, `Mailbox`, auto/synthetic KPI linker) |
| **[`malum-metal/`](malum-metal/README.md)** | Native macOS `Metal.framework` GPU driver, V3D 7.1.7 16-QPU CLE/CSD engine, 29-shader Mesa generator, and native Metal 3D benchmark |
| **[`malum-air2v3d/`](malum-air2v3d/README.md)** | Apple Metal AIR (LLVM bitcode) → Mesa NIR → Broadcom VideoCore VII (`V3D 7.1.7`) QPU shader compiler & test suite |
| **[`malum-bmc/`](malum-bmc/README.md)** | RP2040/Pico automated hardware power-cycle, UART console, and Gigabit DHCP/TFTP netboot harness |
| **[`scripts/`](scripts/check.sh)** & **[`tests/`](tests/)** | Single-command host/CI verification (`scripts/check.sh`), binary/portability audit (`scripts/audit_repo.py`), and deterministic Python unit tests |
| **[`docs/`](docs/MACOS-27-PI5-PORTING-GUIDE.md)** | End-to-end **[macOS 27 on Pi 5 Porting Guide](docs/MACOS-27-PI5-PORTING-GUIDE.md)**, **[ARM64e Translation Architecture](docs/ARM64E-PI5-TRANSLATION-ARCHITECTURE.md)**, **[Execution Ledger](docs/EXECUTION-LEDGER.md)**, **[Install-Chain Trace](docs/INSTALL-TRACE.md)** (bare-clone gaps blocking a reproducible install), live captures, and historical research archive |

---

## Security Posture (read before using this for anything real)

This is a bring-up lab, not a hardened system. To boot Apple's kernelcache on hardware it was not
built for, the build deliberately weakens or removes these protections:

- **Pointer authentication is gone.** Cortex-A76 has no FEAT_PAuth, so `PAC*`/`AUT*` become `NOP`
  and `RETAA`/`BRAA`/`BLRAA` become plain `RET`/`BR`/`BLR`. Pointer integrity checks do not exist.
- **corecrypto's FIPS `__TEXT_EXEC` self-test is bypassed**, and FairPlayIOKit's start is stubbed.
- **SIP is off** (`csr-active-config` 0x1fff), **sealed-system root-hash authentication is off**, the
  **sealed-snapshot check is skipped**, and the `cs_validate_page` taint result is ignored.
- **AMFI stays on**; extra binaries run only if their CDHash is added to the boot trust cache.
- The GPU user client shares one GPU address space across all clients, and the scanout framebuffer
  (memory type `0xFB00`) can be mapped by any client that can open it.

Run it only on a dedicated device with nothing on it that you need to protect.

## Legal & Clean-Room Notice

- **Zero Apple proprietary binaries, IPSWs, kernelcaches, frameworks, or Cryptex images are included in this repository.**
- Users must supply their own legally obtained macOS 27.2.1 (`26B131`) IPSW / root volume to build and boot on their own hardware.
- All BCM2712 hardware drivers (`malum-kext`), Metal runtime (`malum-metal`), binary translation tools (`malum-xlate`), and AIR→NIR→V3D compiler (`malum-air2v3d`) are original clean-room implementations (with Mesa V3D compiler/CLE packet headers used under their MIT license — see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

---

## Supporting Malum

Project Malum is independent research developed in the open. Sponsorships help fund physical test hardware, development infrastructure, and continued research into non-Apple ARM64 platforms.

If you'd like to support the project, consider [sponsoring its development](https://github.com/sponsors/Cam396). Code contributions, hardware testing, documentation, and technical feedback are equally welcome.

---

## License

See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
