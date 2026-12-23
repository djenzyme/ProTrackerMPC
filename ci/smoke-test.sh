#!/bin/bash
# Starts the packaged launcher 10 times with a pretend SD card and no screen, enters a note, answers the quit
# question and checks that the MPC software would be back.   usage: ci/smoke-test.sh <package dir>
set -uo pipefail
PKG=$(realpath "$1")
W=$(mktemp -d)
mkdir "$W/fake" "$W/shots"
printf '#!/bin/sh\necho "systemctl $*" >> %s/systemctl.log\n' "$W" > "$W/fake/systemctl"; chmod +x "$W/fake/systemctl"
cp -r "$PKG" "$W/card"
L="$W/card/Launchers/ProTracker"
sed -i 's/^LOGS=0/LOGS=1/' "$L/run.sh"   # only in this copy: the test reads them
head -c 901120 /dev/zero > "$W/card/ProTracker/Disks/empty.adf"
export PATH="$W/fake:$PATH" SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software SDL_AUDIODRIVER=dummy MPC_TEST="$W/steps" MPC_SHOTS="$W/shots"
printf '1000 button 0x49\n1300 pad 0 100\n1800 shot notes\n2300 button 0x5C\n3000 shot diskop\n' > "$W/steps"
for i in $(seq 10); do
	rm -f "$W/shots/"* "$W/systemctl.log"
	(
		for _ in $(seq 100); do [ -s "$W/shots/diskop.bmp" ] && break; sleep 0.2; done
		sleep 0.5
		pid=$(awk '/^pid/{print $2}' "$L/logs/launch.txt")
		kill -TERM "$pid"; sleep 1.5
		kill -0 "$pid" 2>/dev/null && touch "$W/asked"   # changed song: must ask, not quit
		kill -9 "$pid" 2>/dev/null
	) &
	AZ0X_SCRIPT_SRCDIR="$L" timeout -k 5 60 sh "$L/run.sh"
	wait
	echo "run $i: pictures $(ls "$W/shots" | tr '\n' ' ')$(grep ended "$L/logs/launch.txt")"
	if [ ! -s "$W/shots/notes.bmp" ] || [ ! -s "$W/shots/diskop.bmp" ] || [ ! -e "$W/asked" ]; then
		cat "$L/logs/"*; echo "FAIL"; exit 1
	fi
	rm "$W/asked"
	[ "$(cat "$W/systemctl.log")" = "$(printf 'systemctl stop acvs\nsystemctl start acvs')" ] || { echo "FAIL: MPC software not restarted"; exit 1; }
	[ -e /tmp/protracker.lock ] && { echo "FAIL: lock left behind"; exit 1; }
done
echo > "$W/steps"   # unchanged song: must quit by itself
( sleep 4; kill -TERM "$(awk '/^pid/{print $2}' "$L/logs/launch.txt")" ) &
AZ0X_SCRIPT_SRCDIR="$L" timeout -k 5 30 sh "$L/run.sh"
cat "$L/logs/launch.txt"; grep 'MPC:' "$L/logs/protracker.txt"
grep -q 'ended, status 0' "$L/logs/launch.txt" || { echo "FAIL: did not quit"; exit 1; }
cat "$W/card/ProTracker/Disks/DISKS.txt"
grep -q "^empty.adf: NOT READABLE" "$W/card/ProTracker/Disks/DISKS.txt" || { echo "FAIL: disk list"; exit 1; }
echo "smoke test passed"
