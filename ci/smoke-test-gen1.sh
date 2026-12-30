#!/bin/bash
# Runs the 32-bit programs of a package with the real run.sh, a pretend card, display and MPC One controls, on any machine with qemu-user.
# usage: ci/smoke-test-gen1.sh <package dir>   Environment (optional): QEMU, ARM32, ARM32_ROOT (as in build-gen1.sh), QEMU_ROOT = folder with 32-bit libc and ALSA
set -uo pipefail
QEMU=${QEMU:-qemu-arm-static}; ARM32=${ARM32:-arm-linux-gnueabihf-}; QEMU_ROOT=${QEMU_ROOT:-/}
PKG=$(realpath "$1"); HERE=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d); mkdir "$W/fake" "$W/shots" "$W/real"
fail() { cat "$L/logs/"*; echo "FAIL: $1"; exit 1; }
printf '#!/bin/sh\necho "systemctl $*" >> %s/systemctl.log\n' "$W" > "$W/fake/systemctl"
printf '#!/bin/sh\n[ "$1" = -m ] && echo armv7l || exec /bin/uname "$@"\n' > "$W/fake/uname"
chmod +x "$W/fake/"*
cp -r "$PKG" "$W/card"; L="$W/card/Launchers/ProTracker"; cp "$L/bin32/"* "$W/real/"
"${ARM32}gcc" -std=gnu99 -D_GNU_SOURCE -shared -fPIC ${ARM32_ROOT:+-I$ARM32_ROOT/usr/include} -o "$W/real/fakeseq.so" "$HERE/test/fakeseq.c" -lpthread || exit 1
for b in protracker unpack-disks mpc-exit-button; do
	pre="-E LD_PRELOAD=$W/real/fakeseq.so"; [ $b != unpack-disks ] || pre=
	printf '#!/bin/sh\nexport LD_LIBRARY_PATH=\nexec %s -L %s -E LD_LIBRARY_PATH=%s %s %s "$@"\n' "$QEMU" "$QEMU_ROOT" "$W/real" "$pre" "$W/real/$b" > "$L/bin32/$b"
done
# only in this copy: write logs; the loader check can't read the wrappers made above
sed -i 's/^LOGS=0/LOGS=1/; s/^if \[ $GEN1 = 1 \]; then   # can everything.*/if false; then/' "$L/run.sh"
head -c 901120 /dev/zero > "$W/card/ProTracker/Disks/empty.adf"
export PATH="$W/fake:$PATH" SDL_AUDIODRIVER=dummy MPC_SHOTS="$W/shots" MPC_FAKE_SCREEN="$W/screen" MPC_TEST="$W/steps" FAKESEQ="$W/seq" AZ0X_SCRIPT_SRCDIR="$L"
# REC, pads 1 and 5, SHIFT with +, pad 8; MIDI socket: the note of BROWSE, which must not open Disk Op.; then BROWSE itself
printf '%s\n' '3000 1 1 0x49 127' '3050 1 1 0x49 0' '3300 0 10 0x25 100' '3400 0 10 0x25 0' '3500 0 10 0x28 90' '3700 1 1 0x31 127' '3800 0 1 0x36 127' '3850 0 1 0x36 0' \
	'3900 1 1 0x31 0' '4100 0 10 0x2C 100' '4400 2 1 0x32 100' '6000 0 1 0x32 127' '6050 0 1 0x32 0' '8000 1 1 0x51 127' > "$W/seq"
printf '5500 shot notes\n7500 shot diskop\n' > "$W/steps"
( sleep 12; pid=$(awk '/^pid/{print $2}' "$L/logs/launch.txt"); kill -0 "$pid" 2>/dev/null && touch "$W/asked" ) &
start=$(date +%s); timeout -k 5 60 sh "$L/run.sh"; took=$(($(date +%s) - start)); wait
[ -s "$W/shots/notes.bmp" ] && [ -s "$W/shots/diskop.bmp" ] || fail "no pictures"
cmp -s "$W/shots/notes.bmp" "$W/shots/diskop.bmp" && fail "BROWSE did nothing"
[ -e "$W/asked" ] || fail "did not ask before quitting with a changed song"
grep -q "sending SIGTERM" "$L/logs/launch.txt" && grep -q "sending SIGKILL" "$L/logs/launch.txt" || fail "holding STOP did not quit"
grep -q 'ended, status 137' "$L/logs/launch.txt" || fail "not forced to quit ($took s)"
[ ! -e "$L/PROBLEM.txt" ] || fail "PROBLEM.txt after STOP was held"
[ "$(cat "$W/systemctl.log")" = "$(printf 'systemctl stop acvs\nsystemctl start acvs')" ] || fail "MPC software not restarted"
[ ! -e /tmp/protracker.lock ] || fail "lock left behind"
# unchanged song: STOP held for 1 s quits by itself
printf '4000 1 1 0x51 127\n7000 1 1 0x51 0\n' > "$W/seq"; : > "$W/steps"
timeout -k 5 40 sh "$L/run.sh"; grep -q 'ended, status 0' "$L/logs/launch.txt" || fail "did not quit"
# no display: must say so and bring the MPC software back
: > "$W/systemctl.log"; MPC_FAKE_SCREEN=/nonexistent/x timeout -k 5 40 sh "$L/run.sh"
grep -q 'NO PICTURE' "$L/PROBLEM.txt" "$L/logs/protracker.txt" && [ -e "$L/PROBLEM.txt" ] || fail "no PROBLEM.txt"
tail -1 "$W/systemctl.log" | grep -q 'start acvs' || fail "MPC software not restarted after a failed start"
grep "^empty.adf: NOT READABLE" "$W/card/ProTracker/Disks/DISKS.txt" || fail "disk list"
[ -z "${KEEP:-}" ] || cp "$W/shots/"* "$KEEP"
echo "gen 1 smoke test passed"
