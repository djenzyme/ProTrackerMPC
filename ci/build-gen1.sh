#!/bin/bash
# Adds the programs for first-generation MPCs (32-bit ARM: One, Live, Live II, X, Key 61, Key 37) to a package made by build.sh.
# usage: ci/build-gen1.sh <output dir>   Run from the repository root, with a 32-bit ARM cross-compiler and the ALSA and zlib headers for it.
# Environment (optional): ARM32 = compiler prefix, ARM32_ROOT = folder with usr/include and usr/lib for ALSA and zlib,
# SDL_SRC, PT_SRC, DMS_SRC = local copies instead of downloads
set -euo pipefail
export ARM32="${ARM32:-arm-linux-gnueabihf-}"
OUT=$(realpath -m "${1:-out}")
ROOT=$(pwd)
WORK=$(mktemp -d)
P="$WORK/prefix"
J=$(nproc)
eval "$(grep -E '^(UPSTREAM|COMMIT|SDL_TAG|DMS_COMMIT)=' ci/build.sh)"
CPU="-march=armv7-a -mtune=cortex-a17 -mfpu=neon-vfpv4 -mfloat-abi=hard -D_FILE_OFFSET_BITS=64"
"${ARM32}gcc" -mtune=cortex-a17 -E -x c /dev/null > /dev/null 2>&1 || CPU="${CPU/cortex-a17/cortex-a15}"
INC=; LIB=
[ -z "${ARM32_ROOT:-}" ] || { INC="-I$ARM32_ROOT/usr/include"; LIB="-L$ARM32_ROOT/usr/lib"; }
step() { echo; echo "=== $*"; }
get() { # folder, repository, commit or tag
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" -c advice.detachedHead=false checkout -q FETCH_HEAD
}

step "SDL2 for 32-bit: no GPU, only software drawing and ALSA (the display and touch are in src/mpc_direct.c)"
[ -n "${SDL_SRC:-}" ] || { SDL_SRC="$WORK/SDL"; get "$SDL_SRC" https://github.com/libsdl-org/SDL "refs/tags/$SDL_TAG"; }
cmake -S "$SDL_SRC" -B "$WORK/sdl" -DCMAKE_TOOLCHAIN_FILE="$ROOT/ci/armhf.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_INSTALL_LIBDIR=lib \
	-DCMAKE_C_FLAGS="$CPU $INC" \
	-DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_VULKAN=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_KMSDRM=OFF -DSDL_RPI=OFF \
	-DSDL_ALSA=ON -DSDL_ALSA_SHARED=ON -DSDL_LIBUDEV=OFF -DSDL_JOYSTICK=OFF -DSDL_HAPTIC=OFF -DSDL_SENSOR=OFF -DSDL_HIDAPI=OFF \
	-DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_OSS=OFF -DSDL_ESD=OFF -DSDL_NAS=OFF -DSDL_ARTS=OFF -DSDL_DBUS=OFF -DSDL_IBUS=OFF \
	-DSDL_STATIC=OFF -DSDL_TEST=OFF > "$WORK/sdl.log" 2>&1 || { tail -30 "$WORK/sdl.log"; exit 1; }
grep -E "SDL_ALSA +\(Wanted: ON\): ON" "$WORK/sdl.log" || { echo "SDL_ALSA is off"; exit 1; }
cmake --build "$WORK/sdl" -j "$J" > "$WORK/sdl-build.log" 2>&1 || { grep -A5 error "$WORK/sdl-build.log" | head -40; exit 1; }
cmake --install "$WORK/sdl" > /dev/null

step "pt2-clone $COMMIT with the MPC changes, drawing straight to the display"
S="$WORK/pt2-clone"
if [ -n "${PT_SRC:-}" ]; then cp -r "$PT_SRC" "$S"; rm -rf "$S/.git"; git init -q "$S"; else get "$S" "$UPSTREAM" "$COMMIT"; fi
git -C "$S" apply "$ROOT/patches/pt2-clone-mpc.patch"
mkdir -p "$S/src/mpc"
cp "$ROOT"/src/* "$S/src/mpc/"
SDL2_DIR="$P/lib/cmake/SDL2" cmake -S "$S" -B "$WORK/pt" -DCMAKE_TOOLCHAIN_FILE="$ROOT/ci/armhf.cmake" -DCMAKE_BUILD_TYPE=Release -DSDL2_DIR="$P/lib/cmake/SDL2" \
	-DMPC=ON -DMPC_DIRECT=ON -DCMAKE_C_FLAGS="-std=gnu99 $CPU -I$P/include $INC" -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$WORK/pt/bin" > "$WORK/pt.log" 2>&1 || { tail -40 "$WORK/pt.log"; exit 1; }
grep "Found ALSA" "$WORK/pt.log"
cmake --build "$WORK/pt" -j "$J" > "$WORK/pt-build.log" 2>&1 || { grep -A5 -E 'error|undefined' "$WORK/pt-build.log" | head -60; exit 1; }
grep -A4 'src/mpc/.*warning' "$WORK/pt-build.log" || true

step "helpers"
[ -n "${DMS_SRC:-}" ] || {
	DMS_SRC="$WORK/amiberry-lite"
	git init -q "$DMS_SRC"
	git -C "$DMS_SRC" remote add origin https://github.com/BlitterStudio/amiberry-lite
	git -C "$DMS_SRC" sparse-checkout set --no-cone /src/archivers/dms/
	git -C "$DMS_SRC" fetch -q --depth 1 --filter=blob:none origin "$DMS_COMMIT"
	git -C "$DMS_SRC" -c advice.detachedHead=false checkout -q FETCH_HEAD
}
B="$OUT/Launchers/ProTracker/bin32"
rm -rf "$B"; mkdir -p "$B"
"${ARM32}gcc" -std=gnu99 -O2 -Wall $CPU $INC -o "$B/mpc-exit-button" mpc/mpc-exit-button.c $LIB -lasound
"${ARM32}gcc" -std=gnu99 -O2 -Wall $CPU $INC -c -o "$WORK/unpack-disks.o" mpc/unpack-disks.c
"${ARM32}g++" -std=gnu++11 -O2 -w $CPU $INC -fno-exceptions -fno-rtti -static-libstdc++ -static-libgcc -Impc/dms-shim -I"$DMS_SRC/src/archivers/dms" -o "$B/unpack-disks" \
	mpc/dms.cpp "$DMS_SRC"/src/archivers/dms/*.cpp "$WORK/unpack-disks.o" $LIB -Wl,-Bstatic -lz -Wl,-Bdynamic
cp "$WORK/pt/bin/pt2-clone" "$B/protracker"
cp -L "$P/lib/libSDL2-2.0.so.0" "$B/"
"${ARM32}strip" "$B"/*
chmod 755 "$B"/*

step "checks"
for f in "$B"/*; do
	"${ARM32}readelf" -h "$f" | grep -q 'Machine: *ARM$' || { echo "$f is not 32-bit ARM"; exit 1; }
	"${ARM32}readelf" -A "$f" | grep -q 'Tag_ABI_VFP_args: VFP registers' || { echo "$f: wrong float ABI"; exit 1; }
	"${ARM32}readelf" -d "$f" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'
done | sort -u | tee "$WORK/needed.txt"
if grep -vE '^(libc|libm|libdl|libpthread|librt|libgcc_s|libasound|libSDL2-2\.0|ld-linux-armhf)\.so' "$WORK/needed.txt"; then echo "that library is not on the MPC"; exit 1; fi
new=$(for f in "$B"/*; do "${ARM32}objdump" -T "$f"; done | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
echo "newest needed: $new (MPC software 3.11 for the Live III has 2.39)"
[ "$(printf '%s\n2.39\n' "${new##*_}" | sort -V | tail -1)" = 2.39 ] || { echo "too new"; exit 1; }
du -sh "$B"
