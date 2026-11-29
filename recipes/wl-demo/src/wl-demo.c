/*
 * wl-demo: a small Wayland client.
 *
 * Opens an xdg-shell window drawn into shared memory (wl_shm + memfd),
 * animates it with frame callbacks, draws a dot where the pointer is (red
 * while a button is held) and changes colour on every key press. Esc closes
 * it. Everything it receives is logged to stdout, so tests can follow it.
 *
 *   wl-demo [seconds]     quit after that many seconds (default: run until closed)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

struct buffer {
	struct wl_buffer *wl;
	uint32_t *pixels;
	int width, height, busy;
	size_t size;
};

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct buffer buffers[2];
	int width, height, configured, running;
	double px, py;
	int pointer_in, button;
	uint32_t hue, frames;
	struct timespec start;
} app = { .width = 640, .height = 400, .running = 1 };

static double seconds_since_start(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - app.start.tv_sec) + (now.tv_nsec - app.start.tv_nsec) / 1e9;
}

/* ------------------------------------------------------------ buffers */

static void buffer_release(void *data, struct wl_buffer *wl_buffer)
{
	(void)wl_buffer;
	((struct buffer *)data)->busy = 0;
}

static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void buffer_free(struct buffer *b)
{
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->pixels)
		munmap(b->pixels, b->size);
	memset(b, 0, sizeof(*b));
}

static int buffer_init(struct buffer *b, int width, int height)
{
	int stride = width * 4, fd;
	struct wl_shm_pool *pool;

	b->size = (size_t)stride * height;
	fd = memfd_create("wl-demo", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, b->size) < 0) {
		fprintf(stderr, "wl-demo: shared memory: %s\n", strerror(errno));
		return -1;
	}
	b->pixels = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->pixels == MAP_FAILED) {
		fprintf(stderr, "wl-demo: mmap: %s\n", strerror(errno));
		b->pixels = NULL;
		close(fd);
		return -1;
	}
	pool = wl_shm_create_pool(app.shm, fd, b->size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	b->width = width;
	b->height = height;
	return 0;
}

static struct buffer *next_buffer(void)
{
	int i;

	for (i = 0; i < 2; i++) {
		struct buffer *b = &app.buffers[i];

		if (b->busy)
			continue;
		if (b->wl && (b->width != app.width || b->height != app.height))
			buffer_free(b);
		if (!b->wl && buffer_init(b, app.width, app.height) < 0)
			return NULL;
		return b;
	}
	return NULL;
}

/* ------------------------------------------------------------ drawing */

static uint32_t hue_color(uint32_t hue, int shade)
{
	static const uint32_t palette[] = { 0x3d7eff, 0x2fbf71, 0xff9f1c, 0xb45cff, 0x00b8d9, 0xff5c8a };
	uint32_t c = palette[hue % 6];
	uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;

	r = r * shade / 255;
	g = g * shade / 255;
	b = b * shade / 255;
	return 0xff000000u | r << 16 | g << 8 | b;
}

static void draw(struct buffer *b)
{
	int w = b->width, h = b->height, x, y;
	int phase = (int)(seconds_since_start() * 60);
	int bar = h / 10;

	for (y = 0; y < h; y++) {
		uint32_t *row = b->pixels + (size_t)y * w;

		if (y < bar) {
			/* Title bar stripe. */
			for (x = 0; x < w; x++)
				row[x] = 0xff20232a;
			continue;
		}
		for (x = 0; x < w; x++) {
			int shade = 96 + ((((x + phase) >> 4) + (y >> 4)) & 1) * 64;
			row[x] = hue_color(app.hue, shade);
		}
	}
	/* Moving bar in the title stripe: shows that frames keep coming. */
	for (y = bar / 4; y < bar * 3 / 4; y++)
		for (x = 0; x < w / 6; x++) {
			int xx = (x + phase * 4) % w;
			b->pixels[(size_t)y * w + xx] = 0xffffffff;
		}
	/* Dot under the pointer. */
	if (app.pointer_in) {
		int cx = (int)app.px, cy = (int)app.py, r = 18;

		for (y = cy - r; y <= cy + r; y++)
			for (x = cx - r; x <= cx + r; x++)
				if (x >= 0 && y >= 0 && x < w && y < h &&
				    (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r)
					b->pixels[(size_t)y * w + x] = app.button ? 0xffff3030 : 0xffffffff;
	}
}

static const struct wl_callback_listener frame_listener;

static void redraw(void)
{
	struct buffer *b;
	struct wl_callback *cb;

	if (!app.configured)
		return;
	b = next_buffer();
	if (!b)
		return;
	draw(b);
	wl_surface_attach(app.surface, b->wl, 0, 0);
	wl_surface_damage_buffer(app.surface, 0, 0, b->width, b->height);
	cb = wl_surface_frame(app.surface);
	wl_callback_add_listener(cb, &frame_listener, NULL);
	wl_surface_commit(app.surface);
	b->busy = 1;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
	(void)data;
	(void)time;
	wl_callback_destroy(cb);
	if (++app.frames == 1 || app.frames % 120 == 0)
		printf("wl-demo: frame %u\n", app.frames);
	redraw();
}

static const struct wl_callback_listener frame_listener = { .done = frame_done };

/* ------------------------------------------------------------ input */

static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
			  wl_fixed_t x, wl_fixed_t y)
{
	(void)data; (void)p; (void)serial; (void)s;
	app.pointer_in = 1;
	app.px = wl_fixed_to_double(x);
	app.py = wl_fixed_to_double(y);
	printf("wl-demo: pointer entered at %.0f,%.0f\n", app.px, app.py);
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
	(void)data; (void)p; (void)serial; (void)s;
	app.pointer_in = 0;
	printf("wl-demo: pointer left\n");
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)data; (void)p; (void)time;
	app.px = wl_fixed_to_double(x);
	app.py = wl_fixed_to_double(y);
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time,
			   uint32_t button, uint32_t state)
{
	(void)data; (void)p; (void)serial; (void)time;
	app.button = state == WL_POINTER_BUTTON_STATE_PRESSED;
	printf("wl-demo: button %u %s at %.0f,%.0f\n", button, app.button ? "pressed" : "released",
	       app.px, app.py);
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value)
{
	(void)data; (void)p; (void)time;
	printf("wl-demo: scroll axis %u %.1f\n", axis, wl_fixed_to_double(value));
}

static void pointer_frame(void *data, struct wl_pointer *p) { (void)data; (void)p; }
static void pointer_axis_source(void *data, struct wl_pointer *p, uint32_t s) { (void)data; (void)p; (void)s; }
static void pointer_axis_stop(void *data, struct wl_pointer *p, uint32_t t, uint32_t a)
{ (void)data; (void)p; (void)t; (void)a; }
static void pointer_axis_discrete(void *data, struct wl_pointer *p, uint32_t a, int32_t d)
{ (void)data; (void)p; (void)a; (void)d; }

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

static void keyboard_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size)
{
	(void)data; (void)k;
	printf("wl-demo: got a keymap (format %u, %u bytes)\n", format, size);
	close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s,
			   struct wl_array *keys)
{
	(void)data; (void)k; (void)serial; (void)s; (void)keys;
	printf("wl-demo: keyboard focus\n");
}

static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
	(void)data; (void)k; (void)serial; (void)s;
}

static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time,
			 uint32_t key, uint32_t state)
{
	(void)data; (void)k; (void)serial; (void)time;
	printf("wl-demo: key %u %s\n", key, state ? "pressed" : "released");
	if (!state)
		return;
	if (key == 1)	/* KEY_ESC */
		app.running = 0;
	else
		app.hue++;
}

static void keyboard_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep,
			       uint32_t lat, uint32_t lock, uint32_t group)
{
	(void)data; (void)k; (void)serial; (void)dep; (void)lat; (void)lock; (void)group;
}

static void keyboard_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	(void)data; (void)k; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
	(void)data;
	printf("wl-demo: seat has%s%s\n", caps & WL_SEAT_CAPABILITY_POINTER ? " a pointer" : "",
	       caps & WL_SEAT_CAPABILITY_KEYBOARD ? " a keyboard" : "");
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app.pointer) {
		app.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app.pointer, &pointer_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app.keyboard) {
		app.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app.keyboard, &keyboard_listener, NULL);
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* ------------------------------------------------------------ shell */

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = { .ping = wm_base_ping };

static void xdg_surface_configure(void *data, struct xdg_surface *s, uint32_t serial)
{
	(void)data;
	xdg_surface_ack_configure(s, serial);
	if (!app.configured) {
		app.configured = 1;
		printf("wl-demo: window is %dx%d\n", app.width, app.height);
		redraw();
	}
}

static const struct xdg_surface_listener xdg_surface_listener = { .configure = xdg_surface_configure };

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	(void)data; (void)t; (void)states;
	if (w > 0 && h > 0) {
		app.width = w;
		app.height = h;
	}
}

static void toplevel_close(void *data, struct xdg_toplevel *t)
{
	(void)data; (void)t;
	app.running = 0;
}

static void toplevel_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h)
{
	(void)data; (void)t; (void)w; (void)h;
}

static void toplevel_caps(void *data, struct xdg_toplevel *t, struct wl_array *caps)
{
	(void)data; (void)t; (void)caps;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
	.configure_bounds = toplevel_bounds,
	.wm_capabilities = toplevel_caps,
};

static void registry_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
	(void)data;
	if (!strcmp(iface, wl_compositor_interface.name))
		app.compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		app.shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) {
		app.wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(app.wm_base, &wm_base_listener, NULL);
	} else if (!strcmp(iface, wl_seat_interface.name)) {
		app.seat = wl_registry_bind(reg, name, &wl_seat_interface, version < 5 ? version : 5);
		wl_seat_add_listener(app.seat, &seat_listener, NULL);
	}
}

static void registry_remove(void *data, struct wl_registry *reg, uint32_t name)
{
	(void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_remove,
};

int main(int argc, char **argv)
{
	double limit = argc > 1 ? atof(argv[1]) : 0;
	struct wl_registry *registry;
	int i;

	setvbuf(stdout, NULL, _IOLBF, 0);
	clock_gettime(CLOCK_MONOTONIC, &app.start);

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "wl-demo: can't connect to a Wayland compositor (start one with startwl)\n");
		return 1;
	}
	registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.wm_base) {
		fprintf(stderr, "wl-demo: the compositor lacks wl_compositor, wl_shm or xdg_wm_base\n");
		return 1;
	}
	printf("wl-demo: connected to %s\n", getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "wayland-0");

	app.surface = wl_compositor_create_surface(app.compositor);
	app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
	xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, NULL);
	app.toplevel = xdg_surface_get_toplevel(app.xdg_surface);
	xdg_toplevel_add_listener(app.toplevel, &toplevel_listener, NULL);
	xdg_toplevel_set_title(app.toplevel, "Wasm Linux Wayland demo");
	xdg_toplevel_set_app_id(app.toplevel, "wl-demo");
	wl_surface_commit(app.surface);

	while (app.running) {
		struct pollfd pfd = { .fd = wl_display_get_fd(app.display), .events = POLLIN };

		while (wl_display_prepare_read(app.display) != 0)
			wl_display_dispatch_pending(app.display);
		wl_display_flush(app.display);
		if (poll(&pfd, 1, 100) > 0)
			wl_display_read_events(app.display);
		else
			wl_display_cancel_read(app.display);
		if (wl_display_dispatch_pending(app.display) < 0) {
			fprintf(stderr, "wl-demo: lost the connection to the compositor\n");
			return 1;
		}
		if (limit > 0 && seconds_since_start() > limit)
			break;
	}
	printf("wl-demo: closing after %u frames\n", app.frames);
	for (i = 0; i < 2; i++)
		buffer_free(&app.buffers[i]);
	xdg_toplevel_destroy(app.toplevel);
	xdg_surface_destroy(app.xdg_surface);
	wl_surface_destroy(app.surface);
	wl_display_disconnect(app.display);
	return 0;
}
