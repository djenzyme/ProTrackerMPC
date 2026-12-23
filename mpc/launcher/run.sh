#!/bin/sh
# ProTracker launcher for the MPC Live III (MPC 3.11+, Launchers enhancement on).
# Stops the MPC software, runs the ProTracker 2 clone full screen, and brings the MPC software back when it closes.
# SAVE YOUR MPC PROJECT FIRST: stopping the MPC software discards unsaved changes.
#
# Quit: hold STOP for 1 s; ProTracker asks first if the song has changed (hold 6 s to force it).
#
# On the SD card:
#   Launchers/ProTracker/   this folder; home/.config/protracker/protracker.ini holds ProTracker's own settings
#   ProTracker/             Modules, Samples, and Disks: every disk image there (.adf, .adz, .dms, or a .zip with
#                           them) is unpacked into a folder on the next start; DISKS.txt there lists the results. Disks in the OctaMED launcher's OctaMED/Disks are unpacked here too.

# ---- settings -----------------------------------------------------------------------------------
ROTATION=270        # 270 = landscape the right way up on the MPC Live III
WIDE=0              # 0 = original proportions, black borders at the sides; 1 = fill the width of the screen
VELOCITY=0          # 1 = pads and MIDI keys play as loud as you hit them, and notes are entered with command Cxx
SEPARATION=20       # stereo: 100 = hard left/right like a real Amiga, 20 = good for headphones, 0 = mono
AMIGA=A1200         # A1200 = brighter, A500 = duller (more filtered)
SOUND_BUFFER=512    # smaller = quicker response, larger = safer (256, 512, 1024, 2048)
EXIT_NOTE=0x51      # STOP button
EXIT_HOLD_MS=1000
LOGS=0              # 1 = write logs/ in this folder (troubleshooting); 0 = no logs, to spare the SD card
# -------------------------------------------------------------------------------------------------

D="${AZ0X_SCRIPT_SRCDIR:-$(cd "$(dirname "$0")" && pwd)}"
CARD="$(dirname "$(dirname "$D")")"
P="$CARD/ProTracker"
T=/tmp/protracker
LOCK=/tmp/protracker.lock

mkdir "$LOCK" 2>/dev/null || exit 0
if [ "$LOGS" = 1 ] && mkdir -p "$D/logs" 2>/dev/null; then
	LOG="$D/logs/launch.txt"; APPLOG="$D/logs/protracker.txt"
	: > "$LOG"
else
	LOG=/dev/null; APPLOG=/dev/null
fi
exec >> "$LOG" 2>&1
echo "ProTracker launch $(date)"

STOPPED=0
PID=
finish() {
	trap - EXIT
	[ -n "$PID" ] && kill -9 "$PID" 2>/dev/null   # only when this script is stopped early
	cd /
	rm -rf "$T"
	sync
	if [ "$STOPPED" = 1 ]; then echo "restarting MPC software"; systemctl start acvs; fi
	rmdir "$LOCK"
}
trap finish EXIT
trap 'exit 1' INT TERM HUP

# the card is mounted noexec: run from RAM
rm -rf "$T"
mkdir -p "$T" "$P/Modules" "$P/Samples" "$P/Disks" "$D/home/.config/protracker"
cp -r "$D/bin" "$D/lib" "$T/" || { echo "copy to /tmp failed"; exit 1; }
chmod 755 "$T/bin/"*

# zipped disk images
if command -v unzip > /dev/null; then
	for z in "$P/Disks/"*.zip "$P/Disks/"*.ZIP; do
		[ -f "$z" ] || continue
		mkdir -p "$T/zip"
		unzip -q -o "$z" -d "$T/zip" && find "$T/zip" -type f ! -name '._*' | grep -iE '\.(adf|adz|dms)$' | while read -r f; do
			[ -e "$P/Disks/$(basename "$f")" ] || cp "$f" "$P/Disks/"
		done
		rm -rf "$T/zip"
	done
fi
# DISKS.txt says what became of every disk image; disks that turn out unreadable are also shown on the screen once
"$T/bin/unpack-disks" "$P/Disks" "$P/Disks" "$CARD/OctaMED/Disks" > "$T/disks.txt"
cat "$T/disks.txt"
MPC_MESSAGE=
if ! cmp -s "$T/disks.txt" "$P/Disks/DISKS.txt"; then
	bad=$(grep -c "NOT READABLE" "$T/disks.txt")
	[ "$bad" = 0 ] || MPC_MESSAGE="$bad DISK(S) NOT READABLE: SEE DISKS.TXT IN PROTRACKER/DISKS"
	cp "$T/disks.txt" "$P/Disks/DISKS.txt"
fi
export MPC_MESSAGE

# ProTracker's settings: kept between starts, except those that depend on the MPC or are set above
INI="$D/home/.config/protracker/protracker.ini"
[ -f "$INI" ] || cp "$D/protracker.ini" "$INI"
awk -v dir="$P" -v sep="$SEPARATION" -v model="$AMIGA" -v buf="$SOUND_BUFFER" '
	BEGIN {
		v["DEFAULTDIR"] = dir; v["DEFAULTSMPDIR"] = dir; v["FREQUENCY"] = 44100; v["HWMOUSE"] = "FALSE"; v["FULLSCREEN"] = "FALSE"
		v["STEREOSEPARATION"] = sep; v["FILTERMODEL"] = model; v["BUFFERSIZE"] = buf; v["VSYNCOFF"] = "FALSE"
	}
	{
		line = $0; sub(/\r$/, "", line); k = line; sub(/=.*/, "", k)
		if (line !~ /^;/ && index(line, "=") && (k in v)) line = k "=" v[k]
		print line
	}' "$INI" > "$T/protracker.ini"
cmp -s "$T/protracker.ini" "$INI" || cp "$T/protracker.ini" "$INI"

export LD_LIBRARY_PATH="$T/lib" HOME="$D/home"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}" SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}" AUDIODEV=plughw:0,0
export MPC_ROTATION="$ROTATION" MPC_VELOCITY="$VELOCITY" MPC_WIDE="$WIDE"
sync
STOPPED=1
systemctl stop acvs
sleep 1
cd "$P"
"$T/bin/protracker" > "$APPLOG" 2>&1 &
PID=$!
echo "pid $PID"
"$T/bin/mpc-exit-button" "$PID" "$EXIT_NOTE" "$EXIT_HOLD_MS" "$LOG" /dev/input/event2 &
wait "$PID"
echo "ProTracker ended, status $?"
PID=
