/*
 * Akai MPC Live III support for the ProTracker 2 clone (built with -DMPC=ON).
 *
 * - The 320x255 picture is shown exactly 4x3 (4x2 above the on-screen keyboard), rotated for the portrait panel.
 * - Touch = left mouse button; MPC SHIFT held = right button; two-finger drag = up/down; two-finger tap = keyboard.
 * - Pads and MIDI keyboards play and enter notes, MPC buttons do what ProTracker's own buttons do.
 *
 * Based on the MilkyTracker and OctaMED ports for the MPC (djenzyme). GPL-3.0 or later.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <SDL2/SDL.h>

bool mpc_createWindow(SDL_Window **window, SDL_Renderer **renderer, uint32_t rendererFlags);
void mpc_present(SDL_Texture *picture);
uint32_t mpc_getMouse(int32_t *x, int32_t *y);	// picture pixels; returns SDL's button mask
void mpc_tick(void);							// once per frame, before the mouse and the keys are read
bool mpc_handleEvent(const SDL_Event *event);	// true = used up
void mpc_stop(void);

// pt2_edit.c: play a note (0 = C-1 ... 35 = B-3) like a key press; velocity 1-127, 0 = the sample's own volume
void mpc_playNote(int32_t note, int32_t velocity);

// pt2_diskop.c: name in this row of Disk Op.'s list, or NULL
const char *mpc_diskOpName(int32_t row, bool *isDir);
