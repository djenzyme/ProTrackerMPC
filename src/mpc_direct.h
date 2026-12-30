/*
 * First-generation MPCs (32-bit) have no GPU driver that SDL could use. There, SDL runs with its "dummy" video driver and this
 * draws straight to the display (DRM "dumb" buffer, or /dev/fb0) and reads touch, USB keyboard and mouse from evdev.
 * Based on minisdl.c in SunVoxMPC (djenzyme), which was tested on an MPC One. MIT licence, except scancodes_linux.h (SDL, zlib licence).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DIRECT_WINDOW 0x4731	// windowID of the keys that come from here

typedef struct { uint32_t *px; int w, h, pitch; } direct_t;	// pitch in pixels; the panel as it is built in (portrait)
extern direct_t direct;

bool direct_open(void);
void direct_flush(int firstRow, int lastRow);	// these rows of direct.px have changed
void direct_pump(void);							// reads the input devices and pushes SDL events
void direct_close(void);
