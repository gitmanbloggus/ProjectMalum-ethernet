# `malum-metal` — Native macOS `Metal.framework` Driver & VideoCore VII 16-QPU Engine

`malum-metal` implements a native macOS 27 `Metal.framework` GPU plugin (`arm64` + `arm64e` universal binary) backed directly by physical **Broadcom VideoCore VII (`V3D 7.1.7`, 16-QPU @ 1.0 GHz)** silicon via `malum-kext`.

## Build

From the repository root, on Pi OS (`sudo apt install clang lld`) or any Linux/macOS host with clang and LLVM's `ld64.lld`:

```bash
python3 malum-metal/build_malum_metal.py
```

This writes `build/malum-metal/RavynV3DMetal.bundle` and prints both slices' CDHashes. Pass `build/malum-metal/RavynV3DMetal.bundle/Contents/MacOS/RavynV3DMetal` to `malum_pack.py --extra-bins` so the plugin is in the trust cache, and install the bundle in `/System/Library/Extensions` and `/Library/GPUBundles` on the target.

## Architecture

| File | Role |
|---|---|
| `MalumV3DMetal.m` | Complete Objective-C Metal 3/4 runtime (`MTLDevice`, `MTLCommandQueue`, `MTLCommandBuffer`, `MTLRenderCommandEncoder`, `MTLComputeCommandEncoder`, `MTLBlitCommandEncoder`, `MTLTexture`, `MTLBuffer`, `IOSurface` zero-copy import, SkyLight/QuartzCore/CompositorMetal SPIs, batched single-pass `WindowServer` compositor) |
| `v3d71_hw_engine.h` | Bit-exact V3D 7.1.7 hardware CLE (`CT0` Tile Binner + `CT1` Tile Renderer) & CSD Compute engine using Mesa's official `v3d_packet_v71_pack.h` (`V3D_Z_CLIP_MODE_ZERO_TO_ONE`, 32-bit float Z-buffer, hardware backface culling, hardware premultiplied/straight alpha blending, `64×64` supertiles, `clipper_xy_granularity = 64.0f`) |
| `gen_v3d71_shaders.cpp` | Compiles our 29-program core QPU shader suite directly through Mesa's Broadcom V3D 7.1.7 compiler (`v3d_compile` + `v3d_compute_vpm_config`) at 4× thread occupancy with 0 register spills |
| `v3d71_shaders_gen.h` | Generated 64-bit V3D 7.1.7 QPU machine code & uniform streams for 2D Solid, 2D Bilinear BGRA8, 2D Bilinear RGBA16Float→sRGB, 2D 2-Plane `RGB10A8_2P_XR10`, 2D 5-Tap Liquid Glass Blur, 3D Blinn-Phong Lit, 3D Blinn-Phong Textured, and CSD Compute (`cs_saxpy_f32`, `cs_fill_u32`) |
| `malum_v3d_3d_game.m` | Native `Metal.framework` 3D hardware showcase & benchmark (rotating 3D torus + bilinear-textured cube + orbiting Z-buffered spheres + Liquid Glass HUD at `1280×720` and `1920×1080`) |
| `build_malum_metal.py` | Freestanding cross-compiler (`clang` → `ld64.lld` → `arm64e` USERLAND24 chained-fixup converter → universal fat Mach-O + ad-hoc `CDHash` generator), output as `build/malum-metal/RavynV3DMetal.bundle` |

## WindowServer Gallium path

The arm64e plug-in sends render commands to the arm64 `rwa/malum_gpud` daemon. The daemon
links the MIT-licensed HakiOS Metal-over-Gallium AIR library (Copyright © 2026 HakiOS
contributors), ported to Mesa by DarwinTV, and uses Gallium V3D through [libdrm-xnu](drm-xnu/README.md).
See [AIR tools and licensing](air/README.md) for the source. When both ends negotiate explicit
texture releases, the daemon keeps offscreen render targets across presents until their Metal
textures are released. Older peers use the original wire behavior.

## Hardware Pipeline Features

- **Real Hardware 3D:** Perspective-correct bilinear texturing, per-pixel Blinn-Phong specular lighting, hardware 32-bit float Z-buffer (`EARLY_Z_DIRECTION_LT_LE`), hardware backface culling, and hardware alpha blending.
- **Batched Single-Pass Hardware Desktop Compositing:** Composites `BGRA8` 4K wallpaper, `RGBA16Float` HDR Dock icons (with hardware linear→sRGB gamma), 2-plane `RGB10A8_2P_XR10` Finder windows/shadows, and solid fills inside batched single-syscall `SUBMIT_CL_BATCH` passes directly from zero-copy `IOSurface` memory.
- **Hardware Compute (`MTLComputeCommandEncoder`):** Dispatches 16-QPU SIMD16 compute kernels directly on VideoCore VII CSD (`Selector 6`).
