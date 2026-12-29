ProTracker for the Akai MPC Live III, running natively. Tested on an MPC Live III.

1. Unzip to the top of the SD card (over an older version if you have one: songs, disks and settings stay).
2. Optional: copy Amiga disk images (`.adf`, `.adz`, `.dms`, or a `.zip` with them) to `ProTracker/Disks`. `DISKS.txt` there says what was found on each.
3. Save your MPC project, then start PROTRACKER from the Launchers page.

Quit: hold STOP for 1 s. Controls: `README.txt` in the launcher folder.

Good to know:

- **WAV for the MPC:** MOD2WAV saves the whole song as a 16-bit 44.1 kHz stereo file in the folder that Disk Op. shows. PAT2SMP turns a pattern into a sample, which SAVE SAMPLE in Disk Op. saves as a WAV.
- **Picture:** original proportions; `WIDE=1` in `run.sh` fills the width of the screen.
- **Logs** are off, to spare the SD card. For troubleshooting, set `LOGS=1` in `run.sh`.

Changed since v1.0:

- ProTracker 2 clone updated from v1.95 to v1.96, with its fixes up to 29 December 2026.
- New sound engine, slightly cleaner in the highest frequencies. The Amiga filters are modelled more closely, so songs that use the "LED" filter or `AMIGA=A500` can sound a little different.
- Fixed: a question could get stuck on the screen after the numeric keypad's `.` key (`K.` on the on-screen keyboard).
