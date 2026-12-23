# ProTracker for the Akai MPC Live III

The [ProTracker 2 clone](https://github.com/8bitbubsy/pt2-clone) by Olav Sørensen (8bitbubsy), full screen on the MPC Live III (MPC 3.11
or later, 64-bit), with touch, an on-screen keyboard, and the MPC's pads and buttons. Nothing else is needed: no ROM, no Amiga disks.
**v1.0: tested on an MPC Live III.**

## Install

1. Unzip the release to the top of the MPC's **SD card** (not a USB stick). It adds `Launchers/ProTracker/` and `ProTracker/`.
2. Optional: copy disk images (`.adf`, `.adz`, `.dms`, or a `.zip` with them) to `ProTracker/Disks`. Each becomes a folder the next time ProTracker starts. Disks in
   `OctaMED/Disks` (the OctaMED launcher) are unpacked here too.
   `ProTracker/Disks/DISKS.txt` lists what was found on each. Disk Op. only shows songs until you press LOAD SAMPLE, so sample
   disks look empty at first; songs made in OctaMED only play in OctaMED; most games hide their songs and can't be read.
3. On the MPC: Preferences > Enhancements > Enable Enhancements. **Save your MPC project**: the launcher stops the MPC software.
4. Open the mode menu, go to the page after the last one, press PROTRACKER.

**Quit:** hold STOP for 1 s. ProTracker asks first if the song has changed. Holding STOP for 6 s forces it.

## Controls

| Touch | |
| --- | --- |
| Tap, drag | Left mouse button |
| Hold MPC SHIFT and touch | Right mouse button (faster arrows, play from the cursor, ...) |
| Two-finger tap, or NOTES | On-screen keyboard |
| Two-finger drag | Scroll |
| File list in Disk Op. | Touch it, slide until the big label shows the right name, lift to open. Slide off the list to cancel |

| MPC control | ProTracker | With SHIFT |
| --- | --- | --- |
| Pads 1-16 | Notes from C upwards, for the current sample | |
| - / + | Pads an octave down / up (C-1, C-2, C-3) | |
| PLAY START | Play song from the start | Play pattern |
| PLAY | Play song from this position | Play pattern |
| STOP | Stop | |
| REC | Edit on / off | Record while the pattern plays |
| Data wheel | Up / down | Sample number |
| Data wheel press | Enter | |
| < > (step) | Left / right | |
| << >> (bar) | Previous / next channel | Previous / next song position |
| Step 1, 2, 3, 4 | Disk Op., Sampler, Pos Ed., Edit Op. (again: next page) | |
| Step 5-8 | Channel 1-4 on / off | Only this channel |
| Step 9, 10 | Previous / next sample | |
| Step 11-15 | Row 00, 16, 32, 48, 63 | |
| LOAD, SAVE | Disk Op. | |
| COPY | Copy channel | Paste channel |
| DELETE / ERASE | Delete note | |
| UNDO | Restore the sample (in the Sampler) | |

USB and DIN MIDI keyboards play and enter notes (C-1 is MIDI note 48; notes outside the three octaves are moved into them).
On the on-screen keyboard Shift, Ctrl, Alt and Amiga stay down for the next key. Fn gives F1-F12, the numeric keypad (K) and Home/End/Page.
All of ProTracker's own keys: `Launchers/ProTracker/ProTracker-help.txt`.

Settings are at the top of `Launchers/ProTracker/run.sh`: `WIDE=1` fills the width of the screen, `VELOCITY=1` makes notes as loud as you play them, `SEPARATION=100` is the Amiga's
hard stereo, `AMIGA=A500` the duller sound. The rest is in `home/.config/protracker/protracker.ini` there. Sampling from the MPC's inputs is
not set up. For troubleshooting, `LOGS=1` writes `logs/` in the same folder.

## How it works

`ci/build.sh` fetches pt2-clone at a fixed commit, applies `patches/pt2-clone-mpc.patch` and adds `src/mpc_platform.c`: picture (320x255 shown
exactly 3x3 or 4x3, rotated), touch, keyboard, pads, buttons, MIDI. `mpc/unpack-disks.c` unpacks disk images (`.dms` with xDMS, public domain); `mpc/mpc-exit-button.c` watches STOP;
`ci/smoke-test.sh` starts the result on GitHub's ARM machine (log: branch `ci-results`). To release: change `mpc/VERSION` and push to `main`.

## Licences

pt2-clone: BSD 3-Clause, Olav Sørensen. `src/`, the patch and the helpers in `mpc/`: GPL-3.0 or later (`COPYING`), as they come from the
MilkyTracker and OctaMED ports. `LICENSE` (MIT): build scripts and `mpc/launcher/`.
