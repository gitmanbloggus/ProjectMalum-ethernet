#!/bin/bash
# Project Malum: build HakiOS/DarwinTV's Metal-over-Gallium library (air_metal.c, MIT) for arm64 macOS on top of the
# Mesa v3d cross-build (../drm-xnu/build_mesa_macos.sh, which must have run first), plus the rwa_smoke test.
#
#   AIR_SRC=<dir with air_metal.c, air_to_nir.c ...>  MACOS_SDK=<MacOSX.sdk>  WORK=<mesa-macos work dir>  ./build_rwa_macos.sh
#
# AIR_SRC is DarwinTV's tools/gpu/air (HakiOS, MIT; see ../air/build_air_host.sh, which fetches it).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
DRM=$(cd "$HERE/../drm-xnu" && pwd)
: "${AIR_SRC:?set AIR_SRC}" "${MACOS_SDK:?set MACOS_SDK}" "${WORK:?set WORK}"
T=(-target arm64-apple-macos15.0 -isysroot "$MACOS_SDK")
OUT="${OUT:-$WORK/out/rwa}"
mkdir -p "$OUT"
STAGE="$OUT/air-src"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp "$AIR_SRC"/*.c "$AIR_SRC"/*.h "$STAGE/"
for pf in "$HERE"/patches/*.patch; do
    [ -e "$pf" ] || continue
    patch -d "$STAGE" -p1 --batch --forward -s < "$pf"
done
INC=(-I"$HERE/.." -I"$HERE/shim" -I"$DRM" -I"$DRM/include" -I"$STAGE" -I"$WORK/src/include" -I"$WORK/src/src" -I"$WORK/src/src/gallium/include"
     -I"$WORK/src/src/gallium/auxiliary" -I"$WORK/src/src/gallium/winsys" -I"$WORK/src/src/gallium/drivers"
     -I"$WORK/src/src/compiler" -I"$WORK/src/src/compiler/nir"
     -I"$WORK/build/src" -I"$WORK/build/src/util" -I"$WORK/build/src/compiler" -I"$WORK/build/src/compiler/nir"
     -I"$WORK/build/src/gallium/auxiliary")
CF=("${T[@]}" -O2 -g -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable
    -fno-math-errno -fno-trapping-math -DGALLIUM_V3D)
# Compile with Mesa's own -D set (struct layouts in nir.h depend on it), taken from the v3d objects the drm-xnu build made.
MESA_DEFS=$(cd "$WORK/build" && ninja -t commands src/gallium/drivers/v3d/libv3d.a.p/v3d_context.c.o | tail -1 | tr ' ' '
' | grep -E '^-D' | grep -v PACKAGE_VERSION | sort -u | tr '
' ' ')
CF+=($MESA_DEFS)
OBJS=()
for f in air_bitcode air_layout air_metallib air_module air_print air_to_nir air_intrinsics air_metal; do
    clang "${CF[@]}" "${INC[@]}" -c "$STAGE/$f.c" -o "$OUT/$f.o"
    OBJS+=("$OUT/$f.o")
done
clang "${CF[@]}" "${INC[@]}" -c "$DRM/malum_drm_xnu.c" -o "$OUT/malum_drm_xnu.o"
OBJS+=("$OUT/malum_drm_xnu.o")
llvm-ar rcs "$OUT/libmalum_rwa.a" "${OBJS[@]}"
echo "built $OUT/libmalum_rwa.a"

# rwa_smoke: links the Mesa static libraries the drm-xnu build produced (same list as build_mesa_macos.sh)
cd "$WORK/build"
mapfile -t LIBS < <(ninja -t targets all |
    grep -oE '^[^:]*lib(v3d|v3dwinsys|broadcom[-_a-z0-9]*|v3d_neon|nir|compiler|mesa_util[_a-z0-9]*|gallium|blake3|xmlconfig|v3d-perfcntrs[-a-z0-9]*)[^:]*\.a' |
    grep -v galliumvl | sort -u)
clang "${CF[@]}" "${INC[@]}" -c "$HERE/rwa_smoke.c" -o "$OUT/rwa_smoke.o"
clang++ "${T[@]}" -fuse-ld=lld "$OUT/rwa_smoke.o" "$OUT/libmalum_rwa.a" "${LIBS[@]/#/$WORK/build/}"     -framework IOKit -framework CoreFoundation -lz -o "$OUT/rwa_smoke"
echo "built $OUT/rwa_smoke"

# malum_gpud: the GPU daemon the WindowServer plug-in talks to (see ../malum_gpu_proto.h)
clang "${CF[@]}" "${INC[@]}" -c "$HERE/malum_gpud.c" -o "$OUT/malum_gpud.o"
clang++ "${T[@]}" -fuse-ld=lld "$OUT/malum_gpud.o" "$OUT/libmalum_rwa.a" "${LIBS[@]/#/$WORK/build/}" \
    -framework IOKit -framework CoreFoundation -framework IOSurface -lz -o "$OUT/malum_gpud"
echo "built $OUT/malum_gpud"
