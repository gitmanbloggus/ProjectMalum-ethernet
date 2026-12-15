#!/bin/bash
# Project Malum: host (Linux x86-64) build of HakiOS/DarwinTV's Metal-over-Gallium library (air_metal.c, MIT)
# on top of a host Mesa Gallium software build (llvmpipe / softpipe), plus the offline replay tool rwa_replay_host.
#
#   AIR_SRC=<dir with air_metal.c, air_to_nir.c ...>  MESA_SRC=<mesa src>  MESA_BUILD=<mesa build>  OUT=<out dir>  ./build_rwa_host.sh
#
# AIR_SRC is DarwinTV's tools/gpu/air (HakiOS, MIT; see ../air/build_air_host.sh).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
: "${AIR_SRC:?set AIR_SRC}" "${MESA_SRC:?set MESA_SRC}" "${MESA_BUILD:?set MESA_BUILD}"
OUT="${OUT:-$MESA_BUILD/../out}"
mkdir -p "$OUT"
STAGE="$OUT/air-src"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp "$AIR_SRC"/*.c "$AIR_SRC"/*.h "$STAGE/"
for pf in "$HERE"/patches/*.patch; do
    [ -e "$pf" ] || continue
    patch -d "$STAGE" -p1 --batch --forward -s < "$pf"
done

INC=(-I"$HERE/.." -I"$STAGE"
     -I"$MESA_SRC/include" -I"$MESA_SRC/src" -I"$MESA_SRC/src/gallium/include"
     -I"$MESA_SRC/src/gallium/auxiliary" -I"$MESA_SRC/src/gallium/winsys"
     -I"$MESA_SRC/src/gallium/winsys/sw" -I"$MESA_SRC/src/gallium/drivers"
     -I"$MESA_SRC/src/compiler" -I"$MESA_SRC/src/compiler/nir"
     -I"$MESA_BUILD/src" -I"$MESA_BUILD/src/util" -I"$MESA_BUILD/src/compiler"
     -I"$MESA_BUILD/src/compiler/nir" -I"$MESA_BUILD/src/gallium/auxiliary")

CF=(-O2 -g -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable
    -fno-math-errno -fno-trapping-math -DGALLIUM_LLVMPIPE -DGALLIUM_SOFTPIPE)

# Match Mesa's own -D feature macros (nir.h / Gallium struct layouts depend on them).
mapfile -t MESA_DEFS < <(cd "$MESA_BUILD" && ninja -t commands src/gallium/drivers/llvmpipe/libllvmpipe.a.p/lp_screen.c.o |
    tail -1 | tr ' ' '\n' | grep -E '^-D' | grep -v PACKAGE_VERSION | sort -u)
CF+=("${MESA_DEFS[@]}")

OBJS=()
for f in air_bitcode air_layout air_metallib air_module air_print air_to_nir air_intrinsics air_metal; do
    cc "${CF[@]}" "${INC[@]}" -c "$STAGE/$f.c" -o "$OUT/$f.o"
    OBJS+=("$OUT/$f.o")
done
ar rcs "$OUT/libmalum_rwa_host.a" "${OBJS[@]}"
echo "built $OUT/libmalum_rwa_host.a"

LIBS=(
    "$MESA_BUILD/src/gallium/drivers/llvmpipe/libllvmpipe.a"
    "$MESA_BUILD/src/gallium/drivers/softpipe/libsoftpipe.a"
    "$MESA_BUILD/src/gallium/winsys/sw/null/libws_null.a"
    "$MESA_BUILD/src/gallium/auxiliary/libgallium.a"
    "$MESA_BUILD/src/compiler/nir/libnir.a"
    "$MESA_BUILD/src/compiler/libcompiler.a"
    "$MESA_BUILD/src/util/libmesa_util.a"
    "$MESA_BUILD/src/util/libmesa_util_simd.a"
    "$MESA_BUILD/src/util/libmesa_util_clflush.a"
    "$MESA_BUILD/src/util/libmesa_util_clflushopt.a"
    "$MESA_BUILD/src/util/blake3/libblake3.a"
    "$MESA_BUILD/src/util/libxmlconfig.a"
    "$MESA_BUILD/src/c11/impl/libmesa_util_c11.a"
)
LLVM_FLAGS=($(llvm-config --ldflags --libs))

cc "${CF[@]}" "${INC[@]}" -c "$HERE/rwa_smoke.c" -o "$OUT/rwa_smoke.o"
c++ -O2 -g "$OUT/rwa_smoke.o" "$OUT/libmalum_rwa_host.a" \
    -Wl,--start-group "${LIBS[@]}" -Wl,--end-group \
    "${LLVM_FLAGS[@]}" -ldrm -lz -lm -lpthread -ldl \
    -o "$OUT/rwa_replay_host"
echo "built $OUT/rwa_replay_host"
