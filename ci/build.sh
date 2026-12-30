#!/bin/bash
# Build the ProTracker 2 clone with the MPC changes and package it as a launcher folder.
# Run from the repository root in debian:bookworm on 64-bit ARM.   usage: ci/build.sh <output dir>
set -euo pipefail
UPSTREAM=https://github.com/8bitbubsy/pt2-clone
COMMIT=8d141e365d936c9452584d47f085370ca3f202a7
SDL_TAG=release-2.32.10
DMS_COMMIT=691aa6608c8e5c47f6e3ebf98bd79fa5a3276fef
OUT=$(realpath -m "${1:-out}")
ROOT=$(pwd)
WORK=$(mktemp -d)
P="$WORK/prefix"
J=$(nproc)
step() { echo; echo "=== $*"; }

step "SDL2: KMSDRM, GLES and ALSA only, using the MPC's own GPU and sound libraries at run time"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$SDL_TAG" https://github.com/libsdl-org/SDL "$WORK/SDL"
cmake -S "$WORK/SDL" -B "$WORK/SDL/b" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_INSTALL_LIBDIR=lib \
	-DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_VULKAN=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=ON \
	-DSDL_KMSDRM=ON -DSDL_KMSDRM_SHARED=ON -DSDL_ALSA=ON -DSDL_ALSA_SHARED=ON -DSDL_LIBUDEV=ON \
	-DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_DBUS=OFF -DSDL_IBUS=OFF \
	-DSDL_STATIC=OFF -DSDL_TEST=OFF > "$WORK/sdl.log" || { tail -30 "$WORK/sdl.log"; exit 1; }
for v in SDL_KMSDRM SDL_ALSA SDL_OPENGLES; do grep -E "$v +\(Wanted: ON\): ON" "$WORK/sdl.log" || { echo "$v is off"; exit 1; }; done
cmake --build "$WORK/SDL/b" -j "$J" > /dev/null
cmake --install "$WORK/SDL/b" > /dev/null

step "pt2-clone $COMMIT with the MPC changes"
S="$WORK/pt2-clone"
git init -q "$S"
git -C "$S" fetch -q --depth 1 "$UPSTREAM" "$COMMIT"
git -C "$S" -c advice.detachedHead=false checkout -q FETCH_HEAD
git -C "$S" apply "$ROOT/patches/pt2-clone-mpc.patch"
mkdir -p "$S/src/mpc"
cp "$ROOT"/src/mpc_platform.* "$S/src/mpc/"
F="-I$P/include"
[ "$(uname -m)" != aarch64 ] || F="$F -march=armv8.2-a -mtune=cortex-a76"
cmake -S "$S" -B "$WORK/pt" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$P" -DMPC=ON -DCMAKE_C_FLAGS="$F" \
	-DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$WORK/pt/bin" > "$WORK/pt.log" || { tail -40 "$WORK/pt.log"; exit 1; }
grep "Found ALSA" "$WORK/pt.log"
cmake --build "$WORK/pt" -j "$J" > "$WORK/pt-build.log" 2>&1 || { grep -A5 error "$WORK/pt-build.log" | head -60; exit 1; }

step "helpers"
cc -O2 -Wall -o "$WORK/mpc-exit-button" mpc/mpc-exit-button.c -lasound
# xDMS (public domain) for .dms images, from the emulator the OctaMED launcher uses
A="$WORK/amiberry-lite"
git init -q "$A"
git -C "$A" sparse-checkout set --no-cone /src/archivers/dms/
git -C "$A" fetch -q --depth 1 --filter=blob:none https://github.com/BlitterStudio/amiberry-lite "$DMS_COMMIT"
git -C "$A" remote add origin https://github.com/BlitterStudio/amiberry-lite
git -C "$A" -c remote.origin.promisor=true -c remote.origin.partialclonefilter=blob:none -c advice.detachedHead=false checkout -q FETCH_HEAD
cc -O2 -Wall -c -o "$WORK/unpack-disks.o" mpc/unpack-disks.c
c++ -O2 -w -fno-exceptions -fno-rtti -static-libstdc++ -static-libgcc -Impc/dms-shim -I"$A/src/archivers/dms" -o "$WORK/unpack-disks" mpc/dms.cpp "$A"/src/archivers/dms/*.cpp "$WORK/unpack-disks.o" -lz

step "package"
L="$OUT/Launchers/ProTracker"
rm -rf "$OUT"; mkdir -p "$L/bin" "$L/lib" "$L/licenses" "$OUT/ProTracker/"{Modules,Samples,Disks}
cp mpc/launcher/* "$S/release/other/protracker.ini" "$L/"
# whole-song WAVs at the MPC's own rate (pt2-clone's default is 48000 since v1.96)
sed -i 's/^MOD2WAVFREQUENCY=.*/MOD2WAVFREQUENCY=44100/' "$L/protracker.ini"
grep -q '^MOD2WAVFREQUENCY=44100' "$L/protracker.ini"
cp "$WORK/pt/bin/pt2-clone" "$L/bin/protracker"
cp "$WORK/mpc-exit-button" "$WORK/unpack-disks" "$L/bin/"
strip "$L/bin/"*
chmod 755 "$L/run.sh" "$L/bin/"*
cp README.md "$L/README.txt"
cp "$S/release/help.txt" "$L/ProTracker-help.txt"
cp COPYING "$L/licenses/GPL-3.0 - MPC changes and helpers.txt"
cp "$S/LICENSE" "$L/licenses/pt2-clone.txt"
cp "$S/LICENSES.txt" "$L/licenses/pt2-clone - parts by others.txt"
(cd "$S/src" && find . -iname "*licen*" -type f | while read -r f; do cp "$f" "$L/licenses/pt2-clone - $(echo "${f#./}" | tr / -)"; done)
grep -q "Redistribution and use" "$L/licenses/pt2-clone.txt"
cp "$WORK/SDL/LICENSE.txt" "$L/licenses/SDL2.txt"
echo "Copy .adf disk images here. They are unpacked into folders the next time ProTracker starts." > "$OUT/ProTracker/Disks/README.txt"
echo "Songs (.mod) go here, or anywhere else on the card." > "$OUT/ProTracker/Modules/README.txt"
echo "Samples (WAV, IFF, AIFF, FLAC, raw) go here, or anywhere else on the card." > "$OUT/ProTracker/Samples/README.txt"
{
	echo "ProTrackerMPC $(tr -d ' \r\n' < mpc/VERSION), commit $(git rev-parse HEAD 2>/dev/null || echo unknown)"
	echo "Source: https://github.com/${GITHUB_REPOSITORY:-djenzyme/ProTrackerMPC}"
	echo "ProTracker 2 clone by Olav Sorensen (BSD 3-Clause) $UPSTREAM commit $COMMIT, changed by patches/ and src/ in that repository"
	echo "SDL $SDL_TAG (zlib licence)"
	echo "xDMS by Andre Rodrigues de la Rocha (public domain), as in Amiberry-Lite"
} > "$L/SOURCE.txt"
SYSTEM_LIBS='^(linux-vdso|ld-linux|libc|libm|libdl|libpthread|librt|libstdc\+\+|libgcc_s|libasound)\.'
export LD_LIBRARY_PATH="$P/lib"
for b in "$L/bin/"*; do ldd "$b"; done | awk '/not found/{print "MISSING",$1 > "/dev/stderr"; exit 1} /=> \//{print $3}' | sort -u | while read -r lib; do
	name=$(basename "$lib")
	echo "$name" | grep -Eq "$SYSTEM_LIBS" && continue
	cp -L "$lib" "$L/lib/$name"; echo "bundled $name"
done

step "checks"
[ "$(uname -m)" != aarch64 ] || file "$L/bin/protracker" | grep aarch64
new=$(for f in "$L/bin/"* "$L/lib/"*; do objdump -T "$f"; done | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
echo "newest needed: $new (MPC has 2.39)"
[ "$(printf '%s\n2.39\n' "${new##*_}" | sort -V | tail -1)" = 2.39 ] || { echo "too new"; exit 1; }
if find "$OUT" -iname '*.mod' -o -iname '*.adf' | grep .; then echo "a song or disk image in the package"; exit 1; fi
du -sh "$L"
