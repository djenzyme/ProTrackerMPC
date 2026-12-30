/* See mpc_direct.h. Settings: MPC_FAKE_SCREEN, MPC_FAKE_TOUCH (tests only): files used instead of an 800x1280 display and a touch screen. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <SDL2/SDL.h>
#include "mpc_direct.h"
#include "scancodes_linux.h"
#define SAY(...) do { fprintf(stderr, "MPC: " __VA_ARGS__); fputc('\n', stderr); } while (0)

direct_t direct;
static int drmFd = -1;
static uint32_t fbId, dumbHandle;
static size_t hwSize;
static bool useDirty = true;

static void *mapIt(int fd, size_t size, uint64_t offset)
{
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)offset);
	return p == MAP_FAILED ? NULL : p;
}

#define PTR(x) ((uint64_t)(uintptr_t)(x))

static bool drmTry(const char *path)
{
	const int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return false;
	uint32_t conn[16], enc[16], crtc[16], fbs[16];
	struct drm_mode_card_res r;
	memset(&r, 0, sizeof (r));
	r.count_connectors = r.count_encoders = r.count_crtcs = r.count_fbs = 16;
	r.connector_id_ptr = PTR(conn);
	r.encoder_id_ptr = PTR(enc);
	r.crtc_id_ptr = PTR(crtc);
	r.fb_id_ptr = PTR(fbs);
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r) < 0)
	{
		SAY("%s has no display (%s)", path, strerror(errno));
		close(fd);
		return false;
	}
	for (uint32_t i = 0; i < r.count_connectors && i < 16; i++)
	{
		static struct drm_mode_modeinfo modes[64];
		uint32_t encs[16], props[64];
		uint64_t vals[64];
		struct drm_mode_get_connector c;
		memset(&c, 0, sizeof (c));
		c.connector_id = conn[i];
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0 || c.connection != 1 || !c.count_modes)
			continue;
		if (c.count_modes > 64) c.count_modes = 64;
		if (c.count_encoders > 16) c.count_encoders = 16;
		if (c.count_props > 64) c.count_props = 64;
		c.modes_ptr = PTR(modes);
		c.encoders_ptr = PTR(encs);
		c.props_ptr = PTR(props);
		c.prop_values_ptr = PTR(vals);
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
			continue;
		struct drm_mode_modeinfo mode = modes[0];
		for (uint32_t m = 0; m < c.count_modes && m < 64; m++)
		{
			if (modes[m].type & DRM_MODE_TYPE_PREFERRED)
			{
				mode = modes[m];
				break;
			}
		}
		uint32_t crtcId = 0;
		struct drm_mode_get_encoder e;
		memset(&e, 0, sizeof (e));
		e.encoder_id = c.encoder_id;
		if (c.encoder_id && ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) == 0)
			crtcId = e.crtc_id;
		for (uint32_t k = 0; !crtcId && k < c.count_encoders && k < 16; k++)
		{
			memset(&e, 0, sizeof (e));
			e.encoder_id = encs[k];
			if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) < 0)
				continue;
			for (uint32_t q = 0; q < r.count_crtcs && q < 16; q++)
			{
				if (e.possible_crtcs & (1u << q))
				{
					crtcId = crtc[q];
					break;
				}
			}
		}
		if (!crtcId)
			continue;
		struct drm_mode_create_dumb d;
		memset(&d, 0, sizeof (d));
		d.width = mode.hdisplay;
		d.height = mode.vdisplay;
		d.bpp = 32;
		if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &d) < 0)
		{
			SAY("no display buffer (%s)", strerror(errno));
			continue;
		}
		struct drm_mode_fb_cmd f;
		memset(&f, 0, sizeof (f));
		f.width = d.width;
		f.height = d.height;
		f.pitch = d.pitch;
		f.bpp = 32;
		f.depth = 24;
		f.handle = d.handle;
		struct drm_mode_map_dumb m;
		memset(&m, 0, sizeof (m));
		m.handle = d.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &f) < 0 || ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m) < 0 ||
			(direct.px = mapIt(fd, (size_t)d.size, m.offset)) == NULL)
		{
			SAY("display buffer refused (%s)", strerror(errno));
			continue;
		}
		hwSize = (size_t)d.size;
		memset(direct.px, 0, hwSize);
		// the MPC software may need a moment to let go of the display
		int ok = -1;
		for (int n = 0; n < 25 && ok < 0; n++)
		{
			ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
			struct drm_mode_crtc s;
			memset(&s, 0, sizeof (s));
			s.crtc_id = crtcId;
			s.fb_id = f.fb_id;
			s.set_connectors_ptr = PTR(&conn[i]);
			s.count_connectors = 1;
			s.mode = mode;
			s.mode_valid = 1;
			ok = ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &s);
			if (ok < 0)
				SDL_Delay(200);
		}
		if (ok < 0)
		{
			SAY("the display is in use (%s)", strerror(errno));
			munmap(direct.px, hwSize);
			direct.px = NULL;
			continue;
		}
		drmFd = fd;
		fbId = f.fb_id;
		dumbHandle = d.handle;
		direct.w = mode.hdisplay;
		direct.h = mode.vdisplay;
		direct.pitch = (int)(d.pitch / 4);
		SAY("display %s, %dx%d, %u Hz, connector %u", path, direct.w, direct.h, (unsigned)mode.vrefresh, (unsigned)conn[i]);
		return true;
	}
	close(fd);
	return false;
}

static bool fbdevTry(void)
{
	const int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return false;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd, FBIOGET_FSCREENINFO, &f) == 0 && v.bits_per_pixel == 32)
	{
		hwSize = (size_t)f.line_length * v.yres;
		direct.px = mapIt(fd, hwSize, 0);
		direct.w = (int)v.xres;
		direct.h = (int)v.yres;
		direct.pitch = (int)(f.line_length / 4);
	}
	close(fd);
	if (direct.px == NULL)
		return false;
	SAY("display /dev/fb0, %dx%d", direct.w, direct.h);
	return true;
}

bool direct_open(void)
{
	if (direct.px != NULL)
		return true;
	const char *fake = getenv("MPC_FAKE_SCREEN");
	if (fake != NULL)
	{
		const int fd = open(fake, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0 || ftruncate(fd, 800 * 1280 * 4) != 0)
			return false;
		direct.px = mapIt(fd, hwSize = 800 * 1280 * 4, 0);
		direct.w = direct.pitch = 800;
		direct.h = 1280;
		close(fd);
		return direct.px != NULL;
	}
	for (int i = 0; i < 4; i++)
	{
		char path[32];
		snprintf(path, sizeof (path), "/dev/dri/card%d", i);
		if (drmTry(path))
			return true;
	}
	return fbdevTry();
}

void direct_flush(int firstRow, int lastRow)
{
	if (drmFd < 0 || !useDirty || firstRow > lastRow)
		return;
	struct drm_clip_rect c = { 0, (unsigned short)firstRow, (unsigned short)direct.w, (unsigned short)(lastRow + 1) };
	struct drm_mode_fb_dirty_cmd d;
	memset(&d, 0, sizeof (d));
	d.fb_id = fbId;
	d.num_clips = 1;
	d.clips_ptr = PTR(&c);
	if (ioctl(drmFd, DRM_IOCTL_MODE_DIRTYFB, &d) < 0)
		useDirty = false; // not needed on this display
}

void direct_close(void)
{
	if (direct.px != NULL)
		munmap(direct.px, hwSize);
	direct.px = NULL;
	if (drmFd >= 0)
	{
		ioctl(drmFd, DRM_IOCTL_MODE_RMFB, &fbId);
		struct drm_mode_destroy_dumb d = { dumbHandle };
		ioctl(drmFd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
		ioctl(drmFd, DRM_IOCTL_DROP_MASTER, 0);
		close(drmFd);
	}
	drmFd = -1;
}

// ------------------------------------------------------------------------------------------------
// Input
// ------------------------------------------------------------------------------------------------

enum { TOUCH = 1, KEYS = 2, MOUSE = 4 };
#define SLOTS 10
#define MAX_DEVS 32
typedef struct { int id, x, y; bool was, moved; } slot_t;
typedef struct { int fd, kind, num, cur, x0, x1, y0, y1, dx, dy; bool lost; slot_t s[SLOTS]; } dev_t_;
static dev_t_ devs[MAX_DEVS];
static int numDevs;
static uint16_t keyMods;
#define HAS(bits, n) (((bits)[(n) / 8] >> ((n) & 7)) & 1)

static dev_t_ *freeDev(void)
{
	for (int i = 0; i < numDevs; i++)
	{
		if (devs[i].fd < 0)
			return &devs[i];
	}
	return numDevs < MAX_DEVS ? &devs[numDevs++] : NULL;
}

static void addDev(int fd, int kind, int num)
{
	dev_t_ *d = freeDev();
	if (d == NULL)
	{
		close(fd);
		return;
	}
	memset(d, 0, sizeof (*d));
	d->fd = fd;
	d->kind = kind;
	d->num = num;
	d->x1 = d->y1 = 2047;
	for (int i = 0; i < SLOTS; i++)
		d->s[i].id = -1;
	if (kind == TOUCH)
	{
		struct input_absinfo a;
		if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0 && a.maximum > a.minimum) { d->x0 = a.minimum; d->x1 = a.maximum; }
		if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &a) == 0 && a.maximum > a.minimum) { d->y0 = a.minimum; d->y1 = a.maximum; }
	}
}

// new devices are found every 3 s; those that are of no use are looked at only once
static void scan(void)
{
	static uint32_t ignored;
	for (int n = 0; n < 32; n++)
	{
		char path[40], name[80] = "";
		snprintf(path, sizeof (path), "/dev/input/event%d", n);
		bool known = false;
		for (int i = 0; i < numDevs; i++)
			known |= devs[i].fd >= 0 && devs[i].num == n;
		if (known)
			continue;
		if (access(path, F_OK) != 0)
		{
			ignored &= ~(1u << n);
			continue;
		}
		if (ignored & (1u << n))
			continue;
		const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		uint8_t k[KEY_MAX / 8 + 1] = { 0 }, a[ABS_MAX / 8 + 1] = { 0 }, l[REL_MAX / 8 + 1] = { 0 };
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof (k)), k);
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof (a)), a);
		ioctl(fd, EVIOCGBIT(EV_REL, sizeof (l)), l);
		ioctl(fd, EVIOCGNAME(sizeof (name) - 1), name);
		int kind = 0;
		if (HAS(a, ABS_MT_POSITION_X) && HAS(a, ABS_MT_POSITION_Y))
			kind = TOUCH;
		else
		{
			if (HAS(k, KEY_A) && HAS(k, KEY_Z)) kind |= KEYS;
			if (HAS(l, REL_X) && HAS(k, BTN_LEFT)) kind |= MOUSE;
		}
		if (kind)
		{
			SAY("%s \"%s\":%s%s%s", path, name, (kind & TOUCH) ? " touch" : "", (kind & KEYS) ? " keyboard" : "", (kind & MOUSE) ? " mouse" : "");
			addDev(fd, kind, n);
		}
		else
		{
			close(fd);
			ignored |= 1u << n;
		}
	}
}

static void finger(dev_t_ *d, int i, uint32_t type)
{
	const slot_t *s = &d->s[i];
	SDL_Event e;
	memset(&e, 0, sizeof (e));
	e.type = type;
	e.tfinger.touchId = d->num + 1;
	e.tfinger.fingerId = i;
	e.tfinger.pressure = 1.0f;
	e.tfinger.x = (s->x - d->x0 + 0.5f) / (d->x1 - d->x0 + 1);
	e.tfinger.y = (s->y - d->y0 + 0.5f) / (d->y1 - d->y0 + 1);
	SDL_PushEvent(&e);
}

// after the kernel dropped events: ask it which fingers are really down
static void resync(dev_t_ *d)
{
	struct { uint32_t code; int32_t v[SLOTS]; } id = { ABS_MT_TRACKING_ID, { 0 } }, x = { ABS_MT_POSITION_X, { 0 } }, y = { ABS_MT_POSITION_Y, { 0 } };
	if (ioctl(d->fd, EVIOCGMTSLOTS(sizeof (id)), &id) < 0 || ioctl(d->fd, EVIOCGMTSLOTS(sizeof (x)), &x) < 0 || ioctl(d->fd, EVIOCGMTSLOTS(sizeof (y)), &y) < 0)
		return;
	for (int i = 0; i < SLOTS; i++)
	{
		d->s[i].id = id.v[i];
		d->s[i].x = x.v[i];
		d->s[i].y = y.v[i];
		d->s[i].moved = true;
	}
	struct input_absinfo a;
	if (ioctl(d->fd, EVIOCGABS(ABS_MT_SLOT), &a) == 0)
		d->cur = a.value;
}

static void touchEvent(dev_t_ *d, const struct input_event *v)
{
	if (v->type == EV_SYN && v->code == SYN_DROPPED)
	{
		d->lost = true;
		return;
	}
	if (d->lost)
	{
		if (v->type != EV_SYN || v->code != SYN_REPORT)
			return;
		d->lost = false;
		resync(d);
	}
	if (v->type == EV_ABS)
	{
		slot_t *s = (d->cur >= 0 && d->cur < SLOTS) ? &d->s[d->cur] : NULL;
		if (v->code == ABS_MT_SLOT)
			d->cur = v->value;
		else if (s == NULL)
			return;
		else if (v->code == ABS_MT_TRACKING_ID)
		{
			if (s->was && v->value >= 0 && s->id != v->value)
			{
				finger(d, d->cur, SDL_FINGERUP);
				s->was = false;
			}
			s->id = v->value;
		}
		else if (v->code == ABS_MT_POSITION_X) { s->x = v->value; s->moved = true; }
		else if (v->code == ABS_MT_POSITION_Y) { s->y = v->value; s->moved = true; }
	}
	else if (v->type == EV_SYN && v->code == SYN_REPORT)
	{
		for (int i = 0; i < SLOTS; i++)
		{
			slot_t *s = &d->s[i];
			if (s->id >= 0 && !s->was) { finger(d, i, SDL_FINGERDOWN); s->was = true; }
			else if (s->id < 0 && s->was) { finger(d, i, SDL_FINGERUP); s->was = false; }
			else if (s->was && s->moved) finger(d, i, SDL_FINGERMOTION);
			s->moved = false;
		}
	}
}

static void keyEvent(int code, int value)
{
	static const struct { SDL_Scancode code; uint16_t mod; } mods[8] = {
		{ SDL_SCANCODE_LSHIFT, KMOD_LSHIFT }, { SDL_SCANCODE_RSHIFT, KMOD_RSHIFT }, { SDL_SCANCODE_LCTRL, KMOD_LCTRL }, { SDL_SCANCODE_RCTRL, KMOD_RCTRL },
		{ SDL_SCANCODE_LALT, KMOD_LALT }, { SDL_SCANCODE_RALT, KMOD_RALT }, { SDL_SCANCODE_LGUI, KMOD_LGUI }, { SDL_SCANCODE_RGUI, KMOD_RGUI } };
	if (code < 0 || code >= (int)SDL_arraysize(linux_scancode_table))
		return;
	const SDL_Scancode s = linux_scancode_table[code];
	if (s == SDL_SCANCODE_UNKNOWN)
		return;
	for (int i = 0; i < 8; i++)
	{
		if (mods[i].code == s)
			keyMods = value ? keyMods | mods[i].mod : keyMods & ~mods[i].mod;
	}
	SDL_Event e;
	memset(&e, 0, sizeof (e));
	e.type = value ? SDL_KEYDOWN : SDL_KEYUP;
	e.key.windowID = DIRECT_WINDOW;
	e.key.state = value ? SDL_PRESSED : SDL_RELEASED;
	e.key.repeat = value == 2;
	e.key.keysym.scancode = s;
	e.key.keysym.sym = SDL_GetKeyFromScancode(s);
	e.key.keysym.mod = keyMods;
	SDL_PushEvent(&e);
}

static void otherEvent(dev_t_ *d, const struct input_event *v)
{
	SDL_Event e;
	memset(&e, 0, sizeof (e));
	if (v->type == EV_REL)
	{
		if (v->code == REL_X) d->dx += v->value;
		else if (v->code == REL_Y) d->dy += v->value;
		else if (v->code == REL_WHEEL)
		{
			e.type = SDL_MOUSEWHEEL;
			e.wheel.y = v->value;
			e.wheel.preciseY = (float)v->value;
			SDL_PushEvent(&e);
		}
		return;
	}
	if (d->dx || d->dy) // a click belongs to the place the pointer has moved to
	{
		e.type = SDL_MOUSEMOTION;
		e.motion.xrel = d->dx;
		e.motion.yrel = d->dy;
		d->dx = d->dy = 0;
		SDL_PushEvent(&e);
		memset(&e, 0, sizeof (e));
	}
	if (v->type != EV_KEY)
		return;
	if (v->code >= BTN_LEFT && v->code <= BTN_MIDDLE)
	{
		e.type = v->value ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
		e.button.state = v->value ? SDL_PRESSED : SDL_RELEASED;
		e.button.clicks = 1;
		e.button.button = v->code == BTN_LEFT ? SDL_BUTTON_LEFT : v->code == BTN_RIGHT ? SDL_BUTTON_RIGHT : SDL_BUTTON_MIDDLE;
		SDL_PushEvent(&e);
	}
	else
		keyEvent(v->code, v->value);
}

void direct_pump(void)
{
	static uint32_t last;
	static bool once;
	const uint32_t now = SDL_GetTicks();
	if (!once || now - last > 3000)
	{
		if (!once && getenv("MPC_FAKE_TOUCH") != NULL)
		{
			const int fd = open(getenv("MPC_FAKE_TOUCH"), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd >= 0)
				addDev(fd, TOUCH, 99);
		}
		once = true;
		last = now;
		scan();
	}
	for (int i = 0; i < numDevs; i++)
	{
		dev_t_ *d = &devs[i];
		if (d->fd < 0)
			continue;
		struct input_event v[32];
		ssize_t n;
		while ((n = read(d->fd, v, sizeof (v))) >= (ssize_t)sizeof (v[0]))
		{
			for (int k = 0; k < (int)(n / (ssize_t)sizeof (v[0])); k++)
			{
				if (d->kind & TOUCH) touchEvent(d, &v[k]); else otherEvent(d, &v[k]);
			}
		}
		if (n < 0 && errno == ENODEV) // unplugged: let go of everything that was held
		{
			for (int k = 0; k < SLOTS; k++)
			{
				if (d->s[k].was)
					finger(d, k, SDL_FINGERUP);
			}
			for (int k = 0; keyMods && (d->kind & KEYS) && k < (int)SDL_arraysize(linux_scancode_table); k++)
			{
				if (linux_scancode_table[k] >= SDL_SCANCODE_LCTRL && linux_scancode_table[k] <= SDL_SCANCODE_RGUI)
					keyEvent(k, 0);
			}
			close(d->fd);
			d->fd = -1;
		}
	}
}
