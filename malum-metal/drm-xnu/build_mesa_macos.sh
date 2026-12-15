#!/bin/bash
# Cross-build Mesa's Gallium v3d driver for arm64 macOS (Project Malum) on Linux, over libdrm-xnu.
#
#   MESA_SRC=/path/to/mesa  MACOS_SDK=/path/to/MacOSX.sdk  WORK=/path/to/workdir  ./build_mesa_macos.sh
#
# MESA_SRC must be a git checkout (a detached worktree is made from its HEAD). MACOS_SDK is a macOS SDK
# extracted from Apple's Command Line Tools; it is a local build input only and must never be committed.
# Output: $WORK/out/gallium_tri (a self-test that draws one triangle) and the static libraries in $WORK/build.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
: "${MESA_SRC:?set MESA_SRC}" "${MACOS_SDK:?set MACOS_SDK}" "${WORK:?set WORK}"
T=(-target arm64-apple-macos15.0 -isysroot "$MACOS_SDK")

mkdir -p "$WORK/pc" "$WORK/out"
if [ ! -d "$WORK/src" ]; then
    git -C "$MESA_SRC" worktree add --detach "$WORK/src" HEAD
fi
for patch in "$HERE"/mesa-patches/*.patch; do
    if git -C "$WORK/src" apply --reverse --check "$patch" 2>/dev/null; then
        continue
    fi
    git -C "$WORK/src" apply "$patch"
done

cat > "$WORK/pc/libdrm.pc" <<PC
Name: libdrm
Description: Project Malum libdrm-xnu (IOKit-backed subset)
Version: 2.4.131
Cflags: -I$HERE/include -I$HERE -I$WORK/src/include -I$WORK/src/src/util
Libs:
PC
cat > "$WORK/pc/zlib.pc" <<PC
Name: zlib
Description: macOS SDK zlib
Version: 1.2.12
Cflags:
Libs: -lz
PC
cat > "$WORK/cross-arm64-macos.ini" <<INI
[binaries]
c = ['clang', '-target', 'arm64-apple-macos15.0', '-isysroot', '$MACOS_SDK']
cpp = ['clang++', '-target', 'arm64-apple-macos15.0', '-isysroot', '$MACOS_SDK']
objc = ['clang', '-target', 'arm64-apple-macos15.0', '-isysroot', '$MACOS_SDK']
ar = 'llvm-ar'
ranlib = 'llvm-ranlib'
strip = 'llvm-strip'
pkg-config = 'pkg-config'
c_ld = 'lld'
cpp_ld = 'lld'
objc_ld = 'lld'
[properties]
pkg_config_libdir = '$WORK/pc'
needs_exe_wrapper = true
[host_machine]
system = 'darwin'
subsystem = 'macos'
kernel = 'xnu'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
INI

if [ ! -f "$WORK/build/build.ninja" ]; then
    (cd "$WORK/src" && PKG_CONFIG_LIBDIR="$WORK/pc" meson setup "$WORK/build" --cross-file "$WORK/cross-arm64-macos.ini" \
        -Dgallium-drivers=v3d -Dvulkan-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
        -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled -Dvideo-codecs= -Dzstd=disabled \
        -Dexpat=disabled -Dshader-cache=enabled -Dvalgrind=disabled -Dlibunwind=disabled -Dbuildtype=debugoptimized -Db_ndebug=true)
else
    meson configure "$WORK/build" -Dshader-cache=enabled -Db_ndebug=true
fi

cd "$WORK/build"
mapfile -t LIBS < <(ninja -t targets all |
    grep -oE '^[^:]*lib(v3d|v3dwinsys|broadcom[-_a-z0-9]*|v3d_neon|nir|compiler|mesa_util[_a-z0-9]*|gallium|blake3|xmlconfig|v3d-perfcntrs[-a-z0-9]*)[^:]*\.a' |
    grep -v galliumvl | sort -u)
ninja "${LIBS[@]}"

INC=(-I"$HERE" -I"$HERE/include" -I"$WORK/src/include" -I"$WORK/src/src" -I"$WORK/src/src/gallium/include"
     -I"$WORK/src/src/gallium/auxiliary" -I"$WORK/src/src/gallium/winsys" -I"$WORK/src/src/gallium/drivers"
     -I"$WORK/src/src/compiler/nir" -I"$WORK/build/src" -I"$WORK/build/src/util" -I"$WORK/build/src/compiler" -I"$WORK/build/src/compiler/nir"
     -I"$WORK/build/src/gallium/auxiliary")
# The NIR headers need the same feature macros as the driver that consumes them.
mapfile -t MESA_DEFS < <(ninja -t commands src/gallium/drivers/v3d/libv3d.a.p/v3d_context.c.o |
    tail -1 | tr ' ' '\n' | grep -E '^-D' | grep -v PACKAGE_VERSION | sort -u)
clang "${T[@]}" "${MESA_DEFS[@]}" -O2 -std=gnu11 -Wall -Wno-unused-function "${INC[@]}" -c "$HERE/gallium_tri.c" -o "$WORK/out/gallium_tri.o"
clang "${T[@]}" -O2 -std=gnu11 -Wall "${INC[@]}" -c "$HERE/malum_drm_xnu.c" -o "$WORK/out/malum_drm_xnu.o"
clang++ "${T[@]}" -fuse-ld=lld "$WORK/out/gallium_tri.o" "$WORK/out/malum_drm_xnu.o" "${LIBS[@]/#/$WORK/build/}" \
    -framework IOKit -framework CoreFoundation -lz -o "$WORK/out/gallium_tri"
echo "built $WORK/out/gallium_tri"
