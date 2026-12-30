/*
 * Akai MPC support for the ProTracker 2 clone. See mpc_platform.h.  GPL-3.0 or later.
 * MPC_DIRECT (first-generation MPCs, 32-bit): no GPU, see mpc_direct.h; fewer buttons, see gen1Button().
 *
 * Settings (environment, set by the launcher's run.sh):
 *   MPC_ROTATION   0, 90 or 270 (default 270 when the screen is taller than wide, else 0)
 *   MPC_WIDE       1 = fill the width of the screen; 0 = original proportions
 *   MPC_MESSAGE    shown for a few seconds at the start
 *   MPC_VELOCITY   1 = how hard a pad or key is hit sets the volume, and is entered as command Cxx
 *   MPC_GEN1       1 = buttons of a first-generation MPC (default with MPC_DIRECT)
 *   MPC_SHOTS      debug: folder for BMP files of what the user sees
 *   MPC_TEST       debug: file with timed test steps (see runTest)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL2/SDL.h>
#ifdef MPC_HAVE_ALSA
#include <alsa/asoundlib.h>
#include <poll.h>
#endif
#include "../pt2_header.h"
#include "../pt2_structs.h"
#include "../pt2_bmp.h"
#include "../pt2_helpers.h"
#include "../pt2_replayer.h"
#include "../pt2_visuals.h"
#include "../pt2_mouse.h"
#include "../pt2_posed.h"
#include "../pt2_sampler.h"
#include "../pt2_diskop.h"
#include "../pt2_textout.h"
#include "../pt2_config.h"
#include "mpc_platform.h"
#ifdef MPC_DIRECT
#include "mpc_direct.h"
#define GEN1_DEFAULT 1
#else
#define GEN1_DEFAULT 0
#endif

static int envInt(const char *name, int def)
{
	const char *v = getenv(name);
	return (v != NULL && *v) ? atoi(v) : def;
}

// ------------------------------------------------------------------------------------------------
// Simulated keys and mouse. ProTracker reads the modifier keys and the pointer once per frame, so
// steps that depend on a change of those wait for the next frame.
// ------------------------------------------------------------------------------------------------

enum { STEP_KEY, STEP_POINTER, STEP_BUTTON };
typedef struct { uint8_t kind, down, text; uint16_t mods; int a, b; } step_t;
#define MAX_STEPS 1024
static step_t steps[MAX_STEPS];
static uint32_t stepHead, stepTail;	// tail = next to run
static uint16_t modsSet;
static int pointerX = SCREEN_W / 2, pointerY = SCREEN_H / 2;
static uint32_t buttonMask;

static void addStep(uint8_t kind, uint8_t down, uint16_t mods, uint8_t text, int a, int b)
{
	if (stepHead - stepTail < MAX_STEPS)
	{
		const step_t s = { kind, down, text, mods, a, b };
		steps[stepHead++ % MAX_STEPS] = s;
	}
}

static void key(SDL_Scancode code, bool down, uint16_t mods, uint8_t text)
{
	addStep(STEP_KEY, down, mods, text, code, 0);
}

static void tapKey(SDL_Scancode code, uint16_t mods)
{
	key(code, true, mods, 0);
	key(code, false, mods, 0);
}

static void movePointer(int x, int y)
{
	if (stepHead != stepTail)
	{
		step_t *last = &steps[(stepHead - 1) % MAX_STEPS];
		if (last->kind == STEP_POINTER)
		{
			last->a = x;
			last->b = y;
			return;
		}
	}
	addStep(STEP_POINTER, 0, 0, 0, x, y);
}

static void button(int which, bool down)
{
	addStep(STEP_BUTTON, down, 0, 0, which, 0);
}

static void runSteps(void)
{
	bool pointerMoved = false, first = true;
	while (stepHead != stepTail)
	{
		const step_t s = steps[stepTail % MAX_STEPS];
		SDL_Event e;
		memset(&e, 0, sizeof (e));
		if (s.kind == STEP_POINTER)
		{
			if (!first && !pointerMoved)
				return; // a button before this one must be seen at the old place
			pointerX = s.a;
			pointerY = s.b;
			pointerMoved = true;
		}
		else if (s.kind == STEP_BUTTON)
		{
			if (!first)
				return; // one press or release per frame, and never together with a move
			e.type = s.down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
			e.button.button = (uint8_t)s.a;
			e.button.state = s.down ? SDL_PRESSED : SDL_RELEASED;
			e.button.which = 0x4D5043;
			if (s.down)
				buttonMask |= SDL_BUTTON(s.a);
			else
				buttonMask &= ~SDL_BUTTON(s.a);
			SDL_PushEvent(&e);
			stepTail++;
			return;
		}
		else
		{
			if (s.mods != modsSet)
			{
				if (!first)
					return;
				SDL_SetModState((SDL_Keymod)s.mods);
				modsSet = s.mods;
			}
			e.type = s.down ? SDL_KEYDOWN : SDL_KEYUP;
			e.key.state = s.down ? SDL_PRESSED : SDL_RELEASED;
			e.key.windowID = 0x4D5043;
			e.key.keysym.scancode = (SDL_Scancode)s.a;
			e.key.keysym.sym = SDL_GetKeyFromScancode((SDL_Scancode)s.a);
			e.key.keysym.mod = s.mods;
			SDL_PushEvent(&e);
			if (s.down && s.text && ui.editTextFlag)
			{
				memset(&e, 0, sizeof (e));
				e.type = SDL_TEXTINPUT;
				e.text.text[0] = (char)s.text;
				SDL_PushEvent(&e);
			}
		}
		stepTail++;
		first = false;
	}
	if (modsSet && first) // all done one frame ago
	{
		SDL_SetModState(KMOD_NONE);
		modsSet = 0;
	}
}

// ------------------------------------------------------------------------------------------------
// Picture
// ------------------------------------------------------------------------------------------------

static SDL_Window *window;
static SDL_Renderer *renderer;
#ifdef MPC_DIRECT
static SDL_Surface *landscapePixels;
static uint32_t *expanded;
#define landscape NULL	// the renderer draws into landscapePixels when it has no other target
#else
static SDL_Texture *landscape;
#endif
static SDL_Texture *keyboardTexture;
static int PW, PH, LW, LH, rotation, KH;
static SDL_Rect screenRect;
static bool keyboardVisible, keyboardDirty = true;
static char message[96];
static uint32_t messageUntil;
static char wantShot[64];

static void say(const char *text)
{
	snprintf(message, sizeof (message), "%s", text);
	messageUntil = SDL_GetTicks() + 1000;
}

static void fill(int x, int y, int w, int h, uint32_t rgb)
{
	const SDL_Rect r = { x, y, w, h };
	SDL_SetRenderDrawColor(renderer, (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 255);
	SDL_RenderFillRect(renderer, &r);
}

// ProTracker's own 7x5 letters, enlarged (sx, sy), centred on cx, cy
static void drawText(const char *text, int cx, int cy, int sx, int sy, uint32_t rgb)
{
	int x = cx - ((int)strlen(text) * FONT_CHAR_W * sx) / 2;
	const int y = cy - (FONT_CHAR_H * sy) / 2;
	SDL_SetRenderDrawColor(renderer, (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 255);
	for (; *text; text++, x += FONT_CHAR_W * sx)
	{
		if (*text == ' ')
			continue;
		const uint8_t *src = &fontBMP[(*text & 0x7F) << 3];
		for (int j = 0; j < FONT_CHAR_H; j++, src += 127 * FONT_CHAR_W)
		{
			for (int i = 0; i < FONT_CHAR_W; i++)
			{
				if (src[i])
				{
					const SDL_Rect r = { x + i * sx, y + j * sy, sx, sy };
					SDL_RenderFillRect(renderer, &r);
				}
			}
		}
	}
}

bool mpc_createWindow(SDL_Window **w, SDL_Renderer **r, uint32_t rendererFlags)
{
#ifdef MPC_DIRECT
	// the window is only there because ProTracker asks for one; everything is drawn into landscapePixels
	(void)rendererFlags;
	if (!direct_open())
	{
		fprintf(stderr, "MPC: NO PICTURE: the display could not be opened\n");
		return false;
	}
	*w = window = SDL_CreateWindow("ProTracker", 0, 0, 320, 200, 0);
	if (window == NULL)
		return false;
	PW = direct.w;
	PH = direct.h;
	video.vsync60HzPresent = false;	// ProTracker keeps the time itself
#else
	SDL_DisplayMode dm;
	memset(&dm, 0, sizeof (dm));
	SDL_GetDesktopDisplayMode(0, &dm);
	*w = window = SDL_CreateWindow("ProTracker", 0, 0, dm.w, dm.h, SDL_WINDOW_FULLSCREEN_DESKTOP);
	if (window == NULL)
		return false;
	*r = renderer = SDL_CreateRenderer(window, -1, rendererFlags);
	if (renderer == NULL)
		*r = renderer = SDL_CreateRenderer(window, -1, 0);
	if (renderer == NULL)
		return false;
	if (SDL_GetRendererOutputSize(renderer, &PW, &PH) != 0 || PW <= 0)
		SDL_GetWindowSize(window, &PW, &PH);
#endif
	rotation = envInt("MPC_ROTATION", PH > PW ? 270 : 0);
	if (rotation != 90 && rotation != 270)
		rotation = 0;
#ifdef MPC_DIRECT
	if (PW > PH)
		rotation = 0;	// a panel that is built in as landscape
#endif
	LW = rotation ? PH : PW;
	LH = rotation ? PW : PH;
	KH = LH - 2 * SCREEN_H;	// leaves room for the picture at double height
#ifdef MPC_DIRECT
	landscapePixels = SDL_CreateRGBSurfaceWithFormat(0, LW, LH, 32, SDL_PIXELFORMAT_XRGB8888);
	expanded = malloc((size_t)PW * sizeof (uint32_t));
	if (landscapePixels == NULL || expanded == NULL || (*r = renderer = SDL_CreateSoftwareRenderer(landscapePixels)) == NULL)
		return false;
#else
	landscape = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, LW, LH);
	SDL_SetTextureBlendMode(landscape, SDL_BLENDMODE_NONE);
#endif
	keyboardTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, LW, KH);
	SDL_ShowCursor(SDL_DISABLE);
	fprintf(stderr, "MPC: screen %dx%d, rotation %d, landscape %dx%d\n", PW, PH, rotation, LW, LH);
#ifdef MPC_DIRECT
	return keyboardTexture != NULL;
#else
	return landscape != NULL && keyboardTexture != NULL;
#endif
}

#ifdef MPC_DIRECT
// ------------------------------------------------------------------------------------------------
// Without a GPU. Most frames only change a little of ProTracker's picture, and display memory is slow: only what has changed
// is enlarged and written, already rotated. Anything else (keyboard, labels, another layout) redraws the whole screen.
// ------------------------------------------------------------------------------------------------

static uint32_t shown[SCREEN_W * SCREEN_H];	// ProTracker's picture as it is on the display

static void showAll(void)
{
	const uint32_t *src = landscapePixels->pixels;
	const int sp = landscapePixels->pitch / 4, B = 16;	// small blocks: rotating jumps through memory
	for (int by = 0; by < PH; by += B)
	{
		for (int bx = 0; bx < PW; bx += B)
		{
			const int ey = SDL_min(by + B, PH), ex = SDL_min(bx + B, PW);
			for (int y = by; y < ey; y++)
			{
				uint32_t *d = direct.px + (size_t)y * direct.pitch;
				if (rotation == 270)
					for (int x = bx; x < ex; x++) d[x] = src[(size_t)x * sp + (PH - 1 - y)];
				else if (rotation == 90)
					for (int x = bx; x < ex; x++) d[x] = src[(size_t)(PW - 1 - x) * sp + y];
				else
					for (int x = bx; x < ex; x++) d[x] = src[(size_t)y * sp + x];
			}
		}
	}
	memcpy(shown, video.frameBuffer, sizeof (shown));
	direct_flush(0, PH - 1);
}

static void showChanges(void)
{
	const uint32_t *now = video.frameBuffer;
	const int kx = screenRect.w / SCREEN_W, ky = screenRect.h / SCREEN_H;
	int first = PH, last = -1;
	if (!rotation)
	{
		for (int y = 0; y < SCREEN_H; y++)
		{
			const uint32_t *n = now + y * SCREEN_W;
			if (!memcmp(n, shown + y * SCREEN_W, SCREEN_W * sizeof (uint32_t)))
				continue;
			memcpy(shown + y * SCREEN_W, n, SCREEN_W * sizeof (uint32_t));
			for (int x = 0, i = 0; x < SCREEN_W; x++)
				for (int k = 0; k < kx; k++) expanded[i++] = n[x];
			const int row = screenRect.y + y * ky;
			for (int k = 0; k < ky; k++)
				memcpy(direct.px + (size_t)(row + k) * direct.pitch + screenRect.x, expanded, (size_t)screenRect.w * sizeof (uint32_t));
			first = SDL_min(first, row);
			last = SDL_max(last, row + ky - 1);
		}
		direct_flush(first, last);
		return;
	}
	// a column of the picture is a row of the panel
	static int16_t top[SCREEN_W], bottom[SCREEN_W];
	for (int x = 0; x < SCREEN_W; x++)
	{
		top[x] = SCREEN_H;
		bottom[x] = -1;
	}
	for (int y = 0; y < SCREEN_H; y++)
	{
		const uint32_t *n = now + y * SCREEN_W;
		uint32_t *s = shown + y * SCREEN_W;
		if (!memcmp(n, s, SCREEN_W * sizeof (uint32_t)))
			continue;
		for (int x = 0; x < SCREEN_W; x++)
		{
			if (n[x] != s[x])
			{
				if (top[x] > y) top[x] = (int16_t)y;
				bottom[x] = (int16_t)y;
				s[x] = n[x];
			}
		}
	}
	for (int x = 0; x < SCREEN_W; x++)
	{
		if (bottom[x] < 0)
			continue;
		const int count = bottom[x] - top[x] + 1, X = screenRect.x + x * kx;
		const uint32_t *n = now + top[x] * SCREEN_W + x;
		int row, column;
		if (rotation == 270)
		{
			row = PH - X - kx;
			column = screenRect.y + top[x] * ky;
			for (int y = 0, i = 0; y < count; y++, n += SCREEN_W)
				for (int k = 0; k < ky; k++) expanded[i++] = *n;
		}
		else
		{
			row = X;
			column = PW - screenRect.y - (bottom[x] + 1) * ky;
			for (int y = 0, i = count * ky; y < count; y++, n += SCREEN_W)
				for (int k = 0; k < ky; k++) expanded[--i] = *n;
		}
		for (int k = 0; k < kx; k++)
			memcpy(direct.px + (size_t)(row + k) * direct.pitch + column, expanded, (size_t)(count * ky) * sizeof (uint32_t));
		first = SDL_min(first, row);
		last = SDL_max(last, row + kx - 1);
	}
	direct_flush(first, last);
}
#endif

static void drawKeyboard(void);

// Disk Op.'s file list: its rows are too small for a finger. Touching it only shows the name under the finger in big
// letters; slide to the right one and lift to open it, or slide off the list to leave it.
#define LIST_X 8
#define LIST_W 295
#define LIST_Y 34
#define LIST_ROW 6
static int listRow = -1;	// row under the finger

static bool listShown(void)
{
	return ui.diskOpScreenShown && !ui.askBoxShown && !ui.editTextFlag && !diskop.isFilling;
}

static int rowAt(float X, float Y)
{
	const int x = (int)((X - screenRect.x) * SCREEN_W / screenRect.w), y = (int)((Y - screenRect.y) * SCREEN_H / screenRect.h);
	if (x < LIST_X || x >= LIST_X + LIST_W || y < LIST_Y || y >= LIST_Y + DISKOP_LINES * LIST_ROW)
		return -1;
	return (y - LIST_Y) / LIST_ROW;
}

static void drawList(void)
{
	bool dir = false;
	const char *name = listRow >= 0 ? mpc_diskOpName(listRow, &dir) : NULL;
	if (name == NULL)
		return;
	const int sy = screenRect.h / SCREEN_H, sx = screenRect.w / SCREEN_W;
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(renderer, 0xF0, 0xB0, 0x40, 110);
	const SDL_Rect bar = { screenRect.x + LIST_X * sx, screenRect.y + (LIST_Y + listRow * LIST_ROW) * sy - 1, LIST_W * sx, LIST_ROW * sy };
	SDL_RenderFillRect(renderer, &bar);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	char text[48];
	snprintf(text, sizeof (text), "%s%s", !strcmp(name, "..") ? "PARENT FOLDER" : name, dir && strcmp(name, "..") ? "/" : "");
	int size = 1200 / ((int)strlen(text) * FONT_CHAR_W);
	if (size > 5)
		size = 5;
	const int y = screenRect.y + 110 * sy;
	fill(screenRect.x + 20, y, LW - 40, 76, 0xF0B040);
	drawText(text, LW / 2, y + 38, size, size + 2, 0x101010);
}

static void layout(void)
{
	const int areaH = LH - (keyboardVisible ? KH : 0);
	static int wide = -1;
	if (wide < 0)
		wide = envInt("MPC_WIDE", 0);
	int kx = LW / SCREEN_W, ky = areaH / SCREEN_H;
	if (!wide && kx > LH / SCREEN_H)
		kx = LH / SCREEN_H;	// square pixels, nearly the Amiga's shape; same width with the keyboard open
	if (kx < 1) kx = 1;
	if (ky < 1) ky = 1;
	screenRect.w = SCREEN_W * kx;
	screenRect.h = SCREEN_H * ky;
	screenRect.x = (LW - screenRect.w) / 2;
	screenRect.y = (areaH - screenRect.h) / 2;
}

void mpc_present(SDL_Texture *picture)
{
	layout();
#ifdef MPC_DIRECT
	static bool wasOver = true, wasKeyboard;
	const bool over = listRow >= 0 || (message[0] && (int32_t)(messageUntil - SDL_GetTicks()) > 0);
	if (!over && !wasOver && keyboardVisible == wasKeyboard && !(keyboardVisible && keyboardDirty) && !wantShot[0])
	{
		showChanges();
		return;
	}
	wasOver = over;
	wasKeyboard = keyboardVisible;
#endif
	if (keyboardVisible)
		drawKeyboard();
	SDL_SetRenderTarget(renderer, landscape);
	fill(0, 0, LW, LH, 0);
	SDL_SetTextureScaleMode(picture, SDL_ScaleModeNearest);
	SDL_RenderCopy(renderer, picture, NULL, &screenRect);
	if (keyboardVisible)
	{
		const SDL_Rect kr = { 0, LH - KH, LW, KH };
		SDL_RenderCopy(renderer, keyboardTexture, NULL, &kr);
	}
	drawList();
	if (message[0] && (int32_t)(messageUntil - SDL_GetTicks()) > 0)
	{
		const int s = SDL_clamp((LW - 80) / ((int)strlen(message) * FONT_CHAR_W), 1, 4);
		const int w = (int)strlen(message) * FONT_CHAR_W * s + 60, y = screenRect.y + screenRect.h - 90;
		fill((LW - w) / 2, y, w, 60, 0xF0B040);
		drawText(message, LW / 2, y + 30, s, s + 1, 0x101010);
	}
	if (wantShot[0])
	{
		char name[1024];
		SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, LW, LH, 32, SDL_PIXELFORMAT_XRGB8888);
		if (s != NULL && getenv("MPC_SHOTS") != NULL && SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_XRGB8888, s->pixels, s->pitch) == 0)
		{
			snprintf(name, sizeof (name), "%s/%s.bmp", getenv("MPC_SHOTS"), wantShot);
			SDL_SaveBMP(s, name);
		}
		SDL_FreeSurface(s);
		wantShot[0] = '\0';
	}
#ifdef MPC_DIRECT
	SDL_RenderFlush(renderer);
	showAll();
#else
	SDL_SetRenderTarget(renderer, NULL);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_RenderClear(renderer);
	const SDL_Rect dst = { (PW - LW) / 2, (PH - LH) / 2, LW, LH };
	SDL_RenderCopyEx(renderer, landscape, NULL, &dst, rotation, NULL, SDL_FLIP_NONE);
#endif
}

uint32_t mpc_getMouse(int32_t *x, int32_t *y)
{
	*x = pointerX;
	*y = pointerY;
	return buttonMask;
}

static void panelToLandscape(float px, float py, float *X, float *Y)
{
	switch (rotation)
	{
		case 270: *X = PH - 1 - py; *Y = px; break;
		case 90:  *X = py; *Y = PW - 1 - px; break;
		default:  *X = px; *Y = py; break;
	}
}

static void pointAt(float X, float Y)
{
	if (screenRect.w <= 0)
		return;
	const int x = (int)floorf((X - screenRect.x) * SCREEN_W / screenRect.w);
	const int y = (int)floorf((Y - screenRect.y) * SCREEN_H / screenRect.h);
	movePointer(SDL_clamp(x, 0, SCREEN_W - 1), SDL_clamp(y, 0, SCREEN_H - 1));
}

// ------------------------------------------------------------------------------------------------
// On-screen keyboard. Shift, Ctrl, Alt and Amiga stay down for the next key or touch.
// ------------------------------------------------------------------------------------------------

typedef struct { const char *label, *shifted; SDL_Scancode code; float units; const char *fnLabel; SDL_Scancode fnCode; int special; SDL_Rect r; } vkey_t;
enum { VK_FN = 1, VK_HIDE = 2, VK_MOD = 4 };	// VK_MOD: code holds the SDL modifier
#define S(x) SDL_SCANCODE_##x
#define C1(l, s, c) { l, s, S(c), 1.0f, NULL, 0, 0, {0,0,0,0} }
#define CF(l, s, c, fl, fc) { l, s, S(c), 1.0f, fl, S(fc), 0, {0,0,0,0} }
#define KY(l, c, u) { l, NULL, S(c), u, NULL, 0, 0, {0,0,0,0} }
#define KF(l, c, u, fl, fc) { l, NULL, S(c), u, fl, S(fc), 0, {0,0,0,0} }
#define MD(l, m, u) { l, NULL, (SDL_Scancode)(m), u, NULL, 0, VK_MOD, {0,0,0,0} }
#define SP(l, k, u) { l, NULL, 0, u, NULL, 0, k, {0,0,0,0} }
static vkey_t row0[] = { KY("ESC", ESCAPE, 1.0f), CF("1", "!", 1, "F1", F1), CF("2", "@", 2, "F2", F2), CF("3", "#", 3, "F3", F3), CF("4", "$", 4, "F4", F4),
	CF("5", "%", 5, "F5", F5), CF("6", "^", 6, "F6", F6), CF("7", "&", 7, "F7", F7), CF("8", "*", 8, "F8", F8), CF("9", "(", 9, "F9", F9), CF("0", ")", 0, "F10", F10),
	CF("-", "_", MINUS, "F11", F11), CF("=", "+", EQUALS, "F12", F12), KF("BKSP", BACKSPACE, 2.0f, "INS", INSERT) };
static vkey_t row1[] = { KY("TAB", TAB, 1.5f), C1("Q", "Q", Q), C1("W", "W", W), C1("E", "E", E), C1("R", "R", R), C1("T", "T", T), C1("Y", "Y", Y),
	CF("U", "U", U, "K7", KP_7), CF("I", "I", I, "K8", KP_8), CF("O", "O", O, "K9", KP_9), CF("P", "P", P, "K/", KP_DIVIDE), CF("[", "{", LEFTBRACKET, "K*", KP_MULTIPLY),
	CF("]", "}", RIGHTBRACKET, "K-", KP_MINUS), { "\\", "|", S(BACKSLASH), 1.5f, "KILL", S(NONUSBACKSLASH), 0, {0,0,0,0} } };
static vkey_t row2[] = { MD("CTRL", KMOD_LCTRL, 1.75f), C1("A", "A", A), C1("S", "S", S), C1("D", "D", D), C1("F", "F", F), C1("G", "G", G), C1("H", "H", H),
	CF("J", "J", J, "K4", KP_4), CF("K", "K", K, "K5", KP_5), CF("L", "L", L, "K6", KP_6), CF(";", ":", SEMICOLON, "K+", KP_PLUS), C1("'", "\"", APOSTROPHE),
	KF("ENTER", RETURN, 2.25f, "K ENT", KP_ENTER) };
static vkey_t row3[] = { MD("SHIFT", KMOD_LSHIFT, 2.25f), C1("Z", "Z", Z), C1("X", "X", X), C1("C", "C", C), C1("V", "V", V), C1("B", "B", B), C1("N", "N", N),
	CF("M", "M", M, "K1", KP_1), CF(",", "<", COMMA, "K2", KP_2), CF(".", ">", PERIOD, "K3", KP_3), CF("/", "?", SLASH, "K.", KP_PERIOD),
	KF("UP", UP, 1.0f, "PGUP", PAGEUP), KY("DEL", DELETE, 1.75f) };
static vkey_t row4[] = { SP("FN", VK_FN, 1.25f), MD("ALT", KMOD_LALT, 1.25f), MD("AMIGA", KMOD_LGUI, 1.5f), C1("`", "~", GRAVE), KF("SPACE", SPACE, 5.0f, "K0", KP_0),
	KF("LEFT", LEFT, 1.0f, "HOME", HOME), KF("DOWN", DOWN, 1.0f, "PGDN", PAGEDOWN), KF("RIGHT", RIGHT, 1.0f, "END", END), SP("HIDE", VK_HIDE, 2.0f) };
#define N(a) (int)(sizeof (a) / sizeof (*(a)))
static const struct { vkey_t *keys; int n; } rows[5] = { { row0, N(row0) }, { row1, N(row1) }, { row2, N(row2) }, { row3, N(row3) }, { row4, N(row4) } };

static uint16_t latched;	// SDL modifiers
static bool fnLayer;
static vkey_t *pressed;
static SDL_Scancode pressedCode;
static uint16_t pressedMods;

static void drawKeyboard(void)
{
	if (!keyboardDirty)
		return;
	keyboardDirty = false;
	SDL_SetRenderTarget(renderer, keyboardTexture);
	fill(0, 0, LW, KH, 0x10141C);
	const float unit = LW / 15.0f;
	const int rowH = KH / 5;
	for (int j = 0; j < 5; j++)
	{
		float x = 0.0f;
		for (int i = 0; i < rows[j].n; i++)
		{
			vkey_t *k = &rows[j].keys[i];
			const int x1 = (int)(x + 0.5f), x2 = (int)(x + k->units * unit + 0.5f);
			x += k->units * unit;
			const SDL_Rect r = { x1, j * rowH, x2 - x1, rowH };
			k->r = r;
			const bool lit = k == pressed || ((k->special & VK_MOD) && (latched & (uint16_t)k->code)) || ((k->special & VK_FN) && fnLayer);
			const bool fn = fnLayer && k->fnLabel != NULL;
			fill(x1 + 2, r.y + 2, r.w - 4, r.h - 4, lit ? 0xF0B040 : k->shifted != NULL ? 0x4C5C7C : 0x344058);
			const char *label = fn ? k->fnLabel : ((latched & KMOD_LSHIFT) && k->shifted != NULL) ? k->shifted : k->label;
			const int sx = strlen(label) <= 2 ? 4 : strlen(label) <= 4 ? 2 : 2;
			drawText(label, x1 + r.w / 2, r.y + r.h / 2, sx, sx == 4 ? 5 : 4, lit ? 0x101010 : fn ? 0xFFD060 : 0xF0F0F0);
		}
	}
	SDL_SetRenderTarget(renderer, NULL);
}

static void showKeyboard(bool on)
{
	keyboardVisible = on;
	keyboardDirty = true;
	latched = 0;
	fnLayer = false;
}

#ifdef MPC_DIRECT
// a key of a USB keyboard: the modifiers, and the letter for text fields (US layout, from the table above)
static void usbKey(const SDL_KeyboardEvent *k)
{
	const SDL_Scancode code = k->keysym.scancode;
	const uint16_t mods = k->keysym.mod;
	SDL_SetModState((SDL_Keymod)mods);
	modsSet = 0;
	if (k->type != SDL_KEYDOWN || !ui.editTextFlag || (mods & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)))
		return;
	char c = code == SDL_SCANCODE_SPACE ? ' ' : '\0';
	if (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_0)
		c = "1234567890"[code - SDL_SCANCODE_KP_1];
	for (int j = 0; j < 5; j++)
	{
		for (int i = 0; i < rows[j].n; i++)
		{
			const vkey_t *v = &rows[j].keys[i];
			if (!v->special && v->code == code && v->shifted != NULL)
				c = (mods & KMOD_SHIFT) ? v->shifted[0] : (char)SDL_tolower(v->label[0]);
		}
	}
	if (c)
	{
		SDL_Event e;
		memset(&e, 0, sizeof (e));
		e.type = SDL_TEXTINPUT;
		e.text.text[0] = c;
		SDL_PushEvent(&e);
	}
}
#endif

static void dropLatches(void)
{
	if (latched)
	{
		latched = 0;
		keyboardDirty = true;
	}
}

static void keyboardDown(float X, float Y)
{
	const SDL_Point p = { (int)X, (int)Y - (LH - KH) };
	vkey_t *hit = NULL;
	for (int j = 0; j < 5; j++)
	{
		for (int i = 0; i < rows[j].n; i++)
		{
			if (SDL_PointInRect(&p, &rows[j].keys[i].r))
				hit = &rows[j].keys[i];
		}
	}
	if (hit == NULL)
		return;
	keyboardDirty = true;
	if (hit->special & VK_HIDE) { showKeyboard(false); return; }
	if (hit->special & VK_FN) { fnLayer = !fnLayer; return; }
	if (hit->special & VK_MOD) { latched ^= (uint16_t)hit->code; return; }

	const bool fn = fnLayer && hit->fnLabel != NULL;
	pressed = hit;
	pressedCode = fn ? hit->fnCode : hit->code;
	pressedMods = latched;
	uint8_t text = 0;
	if (!fn && !(latched & ~KMOD_LSHIFT))
	{
		if (pressedCode == SDL_SCANCODE_SPACE)
			text = ' ';
		else if (hit->shifted != NULL)
			text = (uint8_t)((latched & KMOD_LSHIFT) ? hit->shifted[0] : SDL_tolower(hit->label[0]));
	}
	key(pressedCode, true, pressedMods, text);
	dropLatches();
}

static void keyboardUp(void)
{
	if (pressed == NULL)
		return;
	key(pressedCode, false, pressedMods, 0);
	pressed = NULL;
	keyboardDirty = true;
}

// ------------------------------------------------------------------------------------------------
// Touch
// ------------------------------------------------------------------------------------------------

static SDL_atomic_t shiftHeld;	// MPC SHIFT

enum { T_IDLE, T_PENDING, T_PRESSED, T_KEY, T_GESTURE, T_WAIT, T_LIST };
#define MAX_FINGERS 10
static struct { SDL_FingerID id; float y; } fingers[MAX_FINGERS];
static int numFingers, touchState = T_IDLE, gestureFingers, touchButton;
static SDL_TouchID touchId;
static SDL_FingerID primary;
static float startX, startY, curX, curY, gestureY, gestureTravel, scrolled;
static uint32_t downTime;

#define PRESS_DELAY 80		// lets a second finger turn a touch into a gesture
#define MOVE 10.0f
#define SCROLL_STEP 24.0f

static void sendPress(void)
{
	touchButton = SDL_AtomicGet(&shiftHeld) ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
	if (latched)
	{
		SDL_SetModState((SDL_Keymod)latched);	// SHIFT + click on the on-screen keyboard
		modsSet = latched;
	}
	button(touchButton, true);
	if (curX != startX || curY != startY)
		pointAt(curX, curY);
	touchState = T_PRESSED;
}

static void sendRelease(void)
{
	button(touchButton, false);
	dropLatches();
}

static float centreY(void)
{
	float y = 0.0f;
	for (int i = 0; i < numFingers; i++)
		y += fingers[i].y;
	return numFingers ? y / numFingers : 0.0f;
}

static void fingerDown(SDL_FingerID id, float X, float Y)
{
	if (numFingers >= MAX_FINGERS)
		return;
	fingers[numFingers].id = id;
	fingers[numFingers++].y = Y;
	if (numFingers == 1)
	{
		primary = id;
		startX = curX = X;
		startY = curY = Y;
		downTime = SDL_GetTicks();
		if (keyboardVisible && Y >= LH - KH)
		{
			touchState = T_KEY;
			keyboardDown(X, Y);
			return;
		}
		if (listShown() && !latched && !SDL_AtomicGet(&shiftHeld) && rowAt(X, Y) >= 0)
		{
			touchState = T_LIST;
			listRow = rowAt(X, Y);
			return;
		}
		touchState = T_PENDING;
		pointAt(X, Y);
		return;
	}
	if (touchState == T_PENDING || (touchState == T_LIST && SDL_GetTicks() - downTime < 250))
	{
		listRow = -1;
		touchState = T_GESTURE;
		gestureY = centreY();
		gestureTravel = scrolled = 0.0f;
		gestureFingers = 0;
	}
	if (touchState == T_GESTURE && numFingers > gestureFingers)
		gestureFingers = numFingers;
}

static void fingerMove(SDL_FingerID id, float X, float Y)
{
	for (int i = 0; i < numFingers; i++)
	{
		if (fingers[i].id == id)
			fingers[i].y = Y;
	}
	if (id == primary && touchState == T_LIST)
		listRow = rowAt(X, Y);
	else if (id == primary && (touchState == T_PENDING || touchState == T_PRESSED))
	{
		if (touchState == T_PENDING && fabsf(X - startX) <= MOVE && fabsf(Y - startY) <= MOVE)
			return;
		curX = X;
		curY = Y;
		if (touchState == T_PENDING)
			sendPress();
		else
			pointAt(X, Y);
	}
	else if (touchState == T_GESTURE && numFingers >= 2)
	{
		const float y = centreY(), d = y - gestureY;
		gestureY = y;
		gestureTravel += fabsf(d);
		if (gestureTravel < 2 * MOVE)
			return;
		scrolled += d;
		while (fabsf(scrolled) >= SCROLL_STEP)
		{
			if (scrolled > 0) mouseWheelUpHandler(); else mouseWheelDownHandler();
			scrolled -= scrolled > 0 ? SCROLL_STEP : -SCROLL_STEP;
		}
	}
}

static void fingerUp(SDL_FingerID id)
{
	int i = 0;
	while (i < numFingers && fingers[i].id != id)
		i++;
	if (i == numFingers)
		return;
	numFingers--;
	for (; i < numFingers; i++)
		fingers[i] = fingers[i + 1];
	if (id == primary)
	{
		if (touchState == T_LIST)
		{
			if (listRow >= 0 && listShown())
			{
				movePointer(LIST_X + LIST_W / 2, LIST_Y + listRow * LIST_ROW + LIST_ROW / 2);
				button(SDL_BUTTON_LEFT, true);
				button(SDL_BUTTON_LEFT, false);
			}
			listRow = -1;
			touchState = T_WAIT;
		}
		if (touchState == T_PENDING)
			sendPress();
		if (touchState == T_PRESSED)
		{
			sendRelease();
			touchState = T_WAIT;
		}
		else if (touchState == T_KEY)
		{
			keyboardUp();
			touchState = T_WAIT;
		}
	}
	if (numFingers == 0)
	{
		if (touchState == T_GESTURE && gestureFingers == 2 && gestureTravel < 2 * MOVE && SDL_GetTicks() - downTime < 500)
			showKeyboard(!keyboardVisible);
		touchState = T_IDLE;
	}
}

// Two fingers lifted together sometimes arrive as one "up" on the MPC: forget fingers SDL no longer has.
static void resyncFingers(void)
{
	static uint32_t since;
	if (numFingers == 0 || !touchId || SDL_GetTouchDeviceType(touchId) == SDL_TOUCH_DEVICE_INVALID || SDL_GetNumTouchFingers(touchId) > 0)
	{
		since = 0;
		return;
	}
	const uint32_t now = SDL_GetTicks();
	if (!since)
		since = now ? now : 1;
	else if (now - since >= 300)
	{
		while (numFingers > 0)
			fingerUp(fingers[numFingers - 1].id);
		since = 0;
	}
}

// ------------------------------------------------------------------------------------------------
// MPC buttons and pads
// ------------------------------------------------------------------------------------------------

static int padBase = 12;	// pad 1 = C-2; - and + move it by an octave

static void play(bool pattern, bool fromStart)
{
	editor.playMode = pattern ? PLAY_MODE_PATTERN : PLAY_MODE_NORMAL;
	if (pattern)
		modPlay(song->currPattern, DONT_SET_ORDER, DONT_SET_ROW);
	else
		modPlay(DONT_SET_PATTERN, fromStart ? 0 : song->currPos, DONT_SET_ROW);
	editor.currMode = MODE_PLAY;
	pointerSetMode(POINTER_MODE_PLAY, DO_CARRY);
	statusAllRight();
}

static void stop(uint8_t mode)
{
	editor.playMode = PLAY_MODE_NORMAL;
	modStop();
	editor.currMode = mode;
	pointerSetMode(mode == MODE_EDIT ? POINTER_MODE_EDIT : POINTER_MODE_IDLE, DO_CARRY);
	statusAllRight();
}

static void closeScreens(void)
{
	ui.aboutScreenShown = false;
	ui.diskOpScreenShown = false;
	ui.posEdScreenShown = false;
	ui.editOpScreenShown = false;
	editor.blockMarkFlag = false;
	pointerSetPreviousMode();
	setPrevStatusMessage();
	displayMainScreen();
}

static void openDiskOp(void)
{
	if (ui.samplerScreenShown)
		exitFromSam();
	const bool open = ui.diskOpScreenShown;
	closeScreens();
	if (!open)
	{
		ui.diskOpScreenShown = true;
		renderDiskOpScreen();
	}
}

// First-generation MPCs have no step buttons (on the MPC X those notes are Q-Links and number keys), and the MPC One has no arrows.
// Returns the Live III's note for the same job, 0 = done here, or nothing to do.
static int gen1, key61, key37;
static int gen1Button(int note, bool on)
{
	const bool shift = SDL_AtomicGet(&shiftHeld) != 0;
	const bool busy = ui.askBoxShown || ui.editTextFlag || editor.mod2WavOngoing || editor.pat2SmpOngoing || diskop.isFilling;
	if (key61 && note == 0x32)						// the Key 61's second SHIFT
		return 0x31;
	switch (note)
	{
		case 0x7B: return 0x7F;						// MENU: on-screen keyboard
		case 0x32: return 0x5C;						// BROWSE: Disk Op.
		case 0x06: return 0x5D;						// SAMPLE EDIT: Sampler
		case 0x2A: return key37 ? 0x5C : 0x5E;		// NEXT SEQ: Pos Ed. (the Key 37's SAVE: Disk Op.)
		case 0x02: return 0x5F;						// PROGRAM EDIT: Edit Op.
		case 0x23: case 0x24: case 0x25: case 0x26: // PAD BANK A-D: channel 1-4
			return note - 0x23 + 0x60;
		case 0x41: return 0x44;						// cursor left
		case 0x34:									// MAIN: close Disk Op., Sampler and so on
			if (on && !busy)
			{
				if (ui.samplerScreenShown) exitFromSam();
				closeScreens();
			}
			return 0;
		case 0x50:									// OVERDUB: record while the pattern plays
			if (on && !busy && !ui.samplerScreenShown)
			{
				play(true, false);
				editor.currMode = MODE_RECORD;
				pointerSetMode(POINTER_MODE_EDIT, DO_CARRY);
			}
			return 0;
		case 0x36: case 0x37:						// SHIFT and + / -: next / previous channel
			if (!shift || busy)
				return note;
			if (on)
				tapKey(SDL_SCANCODE_TAB, note == 0x36 ? 0 : KMOD_LSHIFT);
			return 0;
		case 0x29: case 0x72: return 0;
		default: return (note >= 0x54 && note <= 0x6E) ? 0 : note;
	}
}

static void mpcButton(int note, bool on)
{
	if (gen1 && (note = gen1Button(note, on)) == 0)
		return;
	if (note == 0x31)
	{
		SDL_AtomicSet(&shiftHeld, on);
		return;
	}
	if (!on)
		return;
	if (note == 0x72 || note == 0x7F)	// NOTES: on-screen keyboard
	{
		showKeyboard(!keyboardVisible);
		return;
	}
	if (note == 0x51)	// STOP
	{
		if (!ui.askBoxShown && !editor.mod2WavOngoing && !editor.pat2SmpOngoing)
			stop(MODE_IDLE);
		return;
	}
	if (ui.askBoxShown || ui.editTextFlag || editor.mod2WavOngoing || editor.pat2SmpOngoing || diskop.isFilling)
	{
		if (note == 0x3A || note == 0x6F) tapKey(SDL_SCANCODE_RETURN, 0);	// data wheel press answers a question
		return;
	}
	const bool shift = SDL_AtomicGet(&shiftHeld) != 0;
	char text[32];
	switch (note)
	{
		case 0x53: play(shift, true); break;			// PLAY START: song from the start (SHIFT: pattern)
		case 0x52: play(shift, false); break;			// PLAY: from this position (SHIFT: pattern)
		case 0x49:										// REC: edit on/off (SHIFT: record while playing the pattern)
			if (ui.samplerScreenShown)
				break;
			if (shift)
			{
				play(true, false);
				editor.currMode = MODE_RECORD;
				pointerSetMode(POINTER_MODE_EDIT, DO_CARRY);
			}
			else
				stop(editor.currMode == MODE_EDIT ? MODE_IDLE : MODE_EDIT);
			break;
		case 0x44: tapKey(SDL_SCANCODE_LEFT, 0); break;
		case 0x45: tapKey(SDL_SCANCODE_RIGHT, 0); break;
		case 0x47: tapKey(shift ? SDL_SCANCODE_LEFT : SDL_SCANCODE_TAB, KMOD_LSHIFT); break;	// << : track (SHIFT: position)
		case 0x48: shift ? tapKey(SDL_SCANCODE_RIGHT, KMOD_LSHIFT) : tapKey(SDL_SCANCODE_TAB, 0); break;
		case 0x38: tapKey(SDL_SCANCODE_UP, 0); break;
		case 0x39: tapKey(SDL_SCANCODE_DOWN, 0); break;
		case 0x42: tapKey(SDL_SCANCODE_RIGHT, 0); break;
		case 0x36: case 0x37:							// + / -
			padBase = SDL_clamp(padBase + (note == 0x36 ? 12 : -12), 0, 24);
			snprintf(text, sizeof (text), "PAD 1 = C-%d", padBase / 12 + 1);
			say(text);
			break;
		case 0x29: case 0x32: case 0x5C: openDiskOp(); break;	// LOAD, SAVE, step 1
		case 0x5D:										// step 2: sampler
			if (ui.samplerScreenShown) exitFromSam(); else { closeScreens(); samplerScreen(); }
			break;
		case 0x5E: if (!ui.samplerScreenShown) { if (!ui.posEdScreenShown) closeScreens(); posEdToggle(); } break;	// step 3
		case 0x5F:										// step 4: the three Edit Op. pages in turn
			if (ui.samplerScreenShown)
				break;
			if (ui.editOpScreenShown)
				ui.editOpScreen = (ui.editOpScreen + 1) % 3;
			else
			{
				closeScreens();
				ui.editOpScreenShown = true;
			}
			renderEditOpScreen();
			break;
		case 0x60: case 0x61: case 0x62: case 0x63:		// step 5-8: channel on/off (SHIFT: only this channel)
			if (shift)
				for (int i = 0; i < 4; i++) editor.muted[i] = i != note - 0x60;
			else
				editor.muted[note - 0x60] ^= 1;
			if (!ui.samplerScreenShown)
				renderMuteButtons();
			snprintf(text, sizeof (text), "CHANNEL %d %s", note - 0x5F, editor.muted[note - 0x60] ? "OFF" : "ON");
			say(text);
			break;
		case 0x64: sampleDownButton(); break;			// step 9, 10: sample
		case 0x65: sampleUpButton(); break;
		case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A:	// step 11-15: F6-F10, rows 0, 16, 32, 48, 63
			tapKey((SDL_Scancode)(SDL_SCANCODE_F6 + note - 0x66), 0);
			break;
		case 0x43: tapKey(SDL_SCANCODE_Z, KMOD_LCTRL); break;	// UNDO: restores the sample in the sampler
		case 0x7A: tapKey(shift ? SDL_SCANCODE_F5 : SDL_SCANCODE_F4, KMOD_LSHIFT); break;	// COPY: track (SHIFT: paste)
		case 0x09: case 0x7C: tapKey(SDL_SCANCODE_DELETE, 0); break;
		case 0x3A: case 0x6F: tapKey(SDL_SCANCODE_RETURN, 0); break;
		default: fprintf(stderr, "MPC: button note 0x%02x (unassigned)\n", note); break;
	}
}

static void wheel(int delta)
{
	int n = abs(delta);
	if (n > 8)
		n = 8;
	if (ui.askBoxShown || ui.editTextFlag)
		return;
	while (n--)
	{
		if (SDL_AtomicGet(&shiftHeld)) { if (delta > 0) sampleUpButton(); else sampleDownButton(); }
		else if (delta > 0) mouseWheelDownHandler();
		else mouseWheelUpHandler();
	}
}

static void playNote(int note, int velocity)
{
	static int useVelocity = -1;
	if (useVelocity < 0)
		useVelocity = envInt("MPC_VELOCITY", 0);
	if (ui.askBoxShown || ui.editTextFlag || editor.mod2WavOngoing || editor.pat2SmpOngoing || song == NULL)
		return;
	while (note < 0) note += 12;
	while (note > 35) note -= 12;
	mpc_playNote(note, useVelocity ? velocity : 0);
}

// ------------------------------------------------------------------------------------------------
// ALSA sequencer. The MIDI thread only posts events.
// ------------------------------------------------------------------------------------------------

enum { EV_BUTTON = 0x4D00, EV_PAD, EV_NOTE, EV_WHEEL };

#ifdef MPC_HAVE_ALSA
static snd_seq_t *seq;
static int inPort;
static bool mpcClient[256];
static SDL_atomic_t running;
static SDL_Thread *midiThread;

static void post(int code, int a, int b)
{
	SDL_Event e;
	memset(&e, 0, sizeof (e));
	e.type = SDL_USEREVENT;
	e.user.code = code;
	e.user.data1 = (void *)(intptr_t)a;
	e.user.data2 = (void *)(intptr_t)b;
	SDL_PushEvent(&e);
}

static int padIndex(int note)
{
	static const uint8_t notes[16] = { 0x25, 0x24, 0x2A, 0x52, 0x28, 0x26, 0x2E, 0x2C, 0x30, 0x2F, 0x2D, 0x2B, 0x31, 0x37, 0x33, 0x35 };
	for (int i = 0; i < 16; i++)
	{
		if (notes[i] == note)
			return i;
	}
	return -1;
}

static void connectPort(int client, int port)
{
	if (client < 0 || client > 255 || client == snd_seq_client_id(seq) || client == SND_SEQ_CLIENT_SYSTEM)
		return;
	snd_seq_client_info_t *ci;
	snd_seq_port_info_t *pi;
	snd_seq_client_info_alloca(&ci);
	snd_seq_port_info_alloca(&pi);
	if (snd_seq_get_any_client_info(seq, client, ci) < 0 || snd_seq_get_any_port_info(seq, client, port, pi) < 0)
		return;
	const char *name = snd_seq_client_info_get_name(ci), *portName = snd_seq_port_info_get_name(pi);
	const unsigned caps = snd_seq_port_info_get_capability(pi), need = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
	if (strstr(name, "Midi Through") || strstr(name, "mpc-exit-button") || (caps & need) != need || (caps & SND_SEQ_PORT_CAP_NO_EXPORT))
		return;
	mpcClient[client] = strstr(name, "MPC") != NULL;
	if (mpcClient[client])
	{
		key61 |= strstr(name, "Key 61") != NULL;
		key37 |= strstr(name, "Key 37") != NULL;
	}
	if (snd_seq_connect_from(seq, inPort, client, port) == 0)
		fprintf(stderr, "MPC: MIDI in from %d:%d %s / %s\n", client, port, name, portName);
}

static bool isDin(int client, int port)
{
	snd_seq_port_info_t *pi;
	snd_seq_port_info_alloca(&pi);
	if (snd_seq_get_any_port_info(seq, client, port, pi) != 0)
		return false;
	const char *name = snd_seq_port_info_get_name(pi);
	return strstr(name, "DIN") || (gen1 && (strstr(name, "MIDI Port") || strstr(name, "MIDI In") || strstr(name, "MIDI Out")));
}

static void midiEvent(const snd_seq_event_t *ev)
{
	const int client = ev->source.client;
	if (ev->type == SND_SEQ_EVENT_PORT_START)
	{
		connectPort(ev->data.addr.client, ev->data.addr.port);
		return;
	}
	const bool note = ev->type == SND_SEQ_EVENT_NOTEON || ev->type == SND_SEQ_EVENT_NOTEOFF;
	const int velocity = ev->type == SND_SEQ_EVENT_NOTEON ? ev->data.note.velocity : 0;
	if (mpcClient[client] && !isDin(client, ev->source.port))
	{
		if (note && ev->data.note.channel == 0)
			post(EV_BUTTON, ev->data.note.note, velocity > 0);
		else if (note && ev->data.note.channel == 9 && velocity > 0 && padIndex(ev->data.note.note) >= 0)
			post(EV_PAD, padIndex(ev->data.note.note), velocity);
		else if (ev->type == SND_SEQ_EVENT_CONTROLLER && ev->data.control.channel == 0 && ev->data.control.param == 0x64)
		{
			const int v = ev->data.control.value & 0x7F;
			post(EV_WHEEL, v <= 0x40 ? v : v - 0x80, 0);
		}
	}
	else if (note && velocity > 0)
		post(EV_NOTE, ev->data.note.note - 48, velocity);	// MIDI 48 = C-1, 60 = C-2
}

static int midiMain(void *unused)
{
	(void)unused;
	struct pollfd pfd[8];
	int n = snd_seq_poll_descriptors_count(seq, POLLIN);
	if (n > 8)
		n = 8;
	snd_seq_poll_descriptors(seq, pfd, (unsigned)n, POLLIN);
	while (SDL_AtomicGet(&running))
	{
		if (poll(pfd, (nfds_t)n, 200) <= 0)
			continue;
		snd_seq_event_t *ev = NULL;
		while (snd_seq_event_input(seq, &ev) >= 0 && ev != NULL)
			midiEvent(ev);
	}
	return 0;
}

static void startMidi(void)
{
	if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0)
	{
		fprintf(stderr, "MPC: cannot open the ALSA sequencer: no pads, buttons or MIDI\n");
		seq = NULL;
		return;
	}
	snd_seq_set_client_name(seq, "ProTracker");
	inPort = snd_seq_create_simple_port(seq, "MIDI in", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE, SND_SEQ_PORT_TYPE_APPLICATION | SND_SEQ_PORT_TYPE_MIDI_GENERIC);
	snd_seq_connect_from(seq, inPort, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
	snd_seq_client_info_t *ci;
	snd_seq_port_info_t *pi;
	snd_seq_client_info_alloca(&ci);
	snd_seq_port_info_alloca(&pi);
	snd_seq_client_info_set_client(ci, -1);
	while (snd_seq_query_next_client(seq, ci) >= 0)
	{
		snd_seq_port_info_set_client(pi, snd_seq_client_info_get_client(ci));
		snd_seq_port_info_set_port(pi, -1);
		while (snd_seq_query_next_port(seq, pi) >= 0)
			connectPort(snd_seq_client_info_get_client(ci), snd_seq_port_info_get_port(pi));
	}
	SDL_AtomicSet(&running, 1);
	midiThread = SDL_CreateThread(midiMain, "midi", NULL);
}

void mpc_stop(void)
{
	SDL_AtomicSet(&running, 0);
	SDL_WaitThread(midiThread, NULL);
	midiThread = NULL;
	if (seq != NULL)
		snd_seq_close(seq);
	seq = NULL;
}
#else
static void startMidi(void) { fprintf(stderr, "MPC: built without ALSA: no pads, buttons or MIDI\n"); }
void mpc_stop(void) {}
#endif

// ------------------------------------------------------------------------------------------------
// Test steps: "<ms> tap X Y | down X Y | move X Y | up | two | button N | hold N | release N | pad N VEL | wheel N | shot NAME"
// ------------------------------------------------------------------------------------------------

static void runTest(void)
{
	static FILE *f;
	static bool opened;
	static int at = -1;
	static char line[256];
	if (!opened)
	{
		opened = true;
		if (getenv("MPC_TEST") != NULL)
			f = fopen(getenv("MPC_TEST"), "r");
	}
	while (f != NULL)
	{
		if (at < 0)
		{
			if (fgets(line, sizeof (line), f) == NULL)
			{
				fclose(f);
				f = NULL;
				return;
			}
			at = atoi(line);
		}
		if (SDL_GetTicks() < (uint32_t)at)
			return;
		at = -1;
		char c[32] = "", arg[64] = "";
		float x = 0.0f, y = 0.0f;
		sscanf(line, "%*d %31s %63s", c, arg);
		sscanf(line, "%*d %*s %f %f", &x, &y);
		const int n = (int)strtol(arg, NULL, 0);
		if (!strcmp(c, "tap")) { fingerDown(1, x, y); fingerUp(1); }
		else if (!strcmp(c, "down")) fingerDown(1, x, y);
		else if (!strcmp(c, "move")) fingerMove(1, x, y);
		else if (!strcmp(c, "up")) fingerUp(1);
		else if (!strcmp(c, "two")) { fingerDown(1, 300, 300); fingerDown(2, 500, 300); fingerUp(1); fingerUp(2); }
		else if (!strcmp(c, "button")) { mpcButton(n, true); mpcButton(n, false); }
		else if (!strcmp(c, "hold")) mpcButton(n, true);
		else if (!strcmp(c, "release")) mpcButton(n, false);
		else if (!strcmp(c, "pad")) playNote(padBase + (int)x, (int)y);
		else if (!strcmp(c, "wheel")) wheel((int)x);
		else if (!strcmp(c, "shot")) snprintf(wantShot, sizeof (wantShot), "%s", arg);
	}
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------

static bool quitAgain;

void mpc_tick(void)
{
	static bool started;
	if (!started)
	{
		started = true;
		SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
		SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
		gen1 = envInt("MPC_GEN1", GEN1_DEFAULT);
		startMidi();
		if (getenv("MPC_MESSAGE") != NULL && *getenv("MPC_MESSAGE"))
		{
			say(getenv("MPC_MESSAGE"));
			messageUntil += 6000;
		}
	}
	runTest();
#ifdef MPC_DIRECT
	direct_pump();
#endif
	if (touchState == T_PENDING && SDL_GetTicks() - downTime >= PRESS_DELAY)
		sendPress();
	resyncFingers();
	if (quitAgain && !ui.askBoxShown)
	{
		SDL_Event q;
		memset(&q, 0, sizeof (q));
		q.type = SDL_QUIT;
		SDL_PushEvent(&q);
		quitAgain = false;
	}
	runSteps();
}

bool mpc_handleEvent(const SDL_Event *e)
{
	static float mouseX, mouseY;
	static bool mouseSeen;
	switch (e->type)
	{
		case SDL_QUIT: // ProTracker ignores this while a question is open: answer that with Esc first
			if (!ui.askBoxShown)
				return false;
			tapKey(SDL_SCANCODE_ESCAPE, 0);
			quitAgain = true;
			return true;
#ifdef MPC_DIRECT
		case SDL_KEYDOWN:
		case SDL_KEYUP:
			if (e->key.windowID == DIRECT_WINDOW)
				usbKey(&e->key);
			return false;
#endif
		case SDL_FINGERDOWN:
		case SDL_FINGERMOTION:
		case SDL_FINGERUP:
		{
			float X, Y;
			touchId = e->tfinger.touchId;
			panelToLandscape(e->tfinger.x * PW, e->tfinger.y * PH, &X, &Y);
			if (e->type == SDL_FINGERDOWN) fingerDown(e->tfinger.fingerId, X, Y);
			else if (e->type == SDL_FINGERMOTION) fingerMove(e->tfinger.fingerId, X, Y);
			else fingerUp(e->tfinger.fingerId);
			return true;
		}
		case SDL_MOUSEMOTION: // USB mouse
			if (e->motion.which == SDL_TOUCH_MOUSEID)
				return true;
			if (!mouseSeen)
			{
				mouseSeen = true;
				SDL_SetRelativeMouseMode(SDL_TRUE);
				mouseX = LW / 2.0f;
				mouseY = LH / 2.0f;
			}
			mouseX = SDL_clamp(mouseX + e->motion.xrel, 0.0f, (float)(LW - 1));
			mouseY = SDL_clamp(mouseY + e->motion.yrel, 0.0f, (float)(LH - 1));
			pointAt(mouseX, mouseY);
			return true;
		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			if (e->button.which == 0x4D5043)
				return false; // ours, from runSteps()
			if (e->button.which == SDL_TOUCH_MOUSEID)
				return true;
			if (keyboardVisible && mouseY >= LH - KH)
			{
				if (e->type == SDL_MOUSEBUTTONDOWN) fingerDown(-1, mouseX, mouseY); else fingerUp(-1);
				return true;
			}
			button(e->button.button, e->type == SDL_MOUSEBUTTONDOWN);
			return true;
		case SDL_USEREVENT:
		{
			const int a = (int)(intptr_t)e->user.data1, b = (int)(intptr_t)e->user.data2;
			switch (e->user.code)
			{
				case EV_BUTTON: mpcButton(a, b != 0); return true;
				case EV_PAD: playNote(padBase + a, b); return true;
				case EV_NOTE: playNote(a, b); return true;
				case EV_WHEEL: wheel(a); return true;
				default: return false;
			}
		}
		default:
			return false;
	}
}
