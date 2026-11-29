/*
 * drmdemo: take over the screen through DRM/KMS and draw.
 *
 * Uses only the kernel interface (no libdrm): find a connector and its
 * preferred mode, create a dumb buffer, map it, put it on the CRTC and
 * animate. A square follows the pointer (/dev/input/event*), Esc quits.
 *
 *   drmdemo [seconds]     (default 10)
 */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define PTR(p) ((uint64_t)(uintptr_t)(p))

static int drm_ioctl(int fd, unsigned long req, void *arg)
{
	int ret;

	do
		ret = ioctl(fd, req, arg);
	while (ret == -1 && (errno == EINTR || errno == EAGAIN));
	return ret;
}

static void die(const char *what)
{
	fprintf(stderr, "drmdemo: %s: %s\n", what, strerror(errno));
	exit(1);
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Pointer and keyboard: every /dev/input/event* we can open. */
static struct pollfd inputs[8];
static int ninputs, nevents, debug;
static double t_start;

static void open_inputs(void)
{
	char path[32];
	int i;

	for (i = 0; i < 8 && ninputs < 8; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		inputs[ninputs].fd = fd;
		inputs[ninputs].events = POLLIN;
		ninputs++;
	}
}

/* Returns 1 when Esc was pressed. */
static int read_inputs(int *px, int *py, int w, int h, int *buttons)
{
	struct input_event ev[32];
	int i, j, quit = 0;

	if (!ninputs || poll(inputs, ninputs, 0) <= 0)
		return 0;
	for (i = 0; i < ninputs; i++) {
		ssize_t n;

		if (!(inputs[i].revents & POLLIN))
			continue;
		while ((n = read(inputs[i].fd, ev, sizeof(ev))) > 0) {
			for (j = 0; j < n / (ssize_t)sizeof(ev[0]); j++) {
				nevents++;
				if (debug) {
					struct timespec rt;

					clock_gettime(CLOCK_REALTIME, &rt);
					printf("drmdemo: +%.3f s event type=%u code=%u value=%d, %.1f ms after the kernel got it\n",
					       now() - t_start, ev[j].type, ev[j].code, ev[j].value,
					       (rt.tv_sec - ev[j].input_event_sec) * 1e3 +
					       (rt.tv_nsec / 1e3 - ev[j].input_event_usec) / 1e3);
				}
				if (ev[j].type == EV_ABS && ev[j].code == ABS_X)
					*px = (int)((long long)ev[j].value * (w - 1) / 32767);
				else if (ev[j].type == EV_ABS && ev[j].code == ABS_Y)
					*py = (int)((long long)ev[j].value * (h - 1) / 32767);
				else if (ev[j].type == EV_KEY && ev[j].code == BTN_LEFT)
					*buttons = ev[j].value;
				else if (ev[j].type == EV_KEY && ev[j].code == KEY_ESC && ev[j].value == 1)
					quit = 1;
			}
		}
	}
	return quit;
}

int main(int argc, char **argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 10;
	struct drm_mode_card_res res = { 0 };
	struct drm_mode_get_connector conn = { 0 };
	struct drm_mode_modeinfo *modes, mode;
	struct drm_mode_create_dumb dumb = { 0 };
	struct drm_mode_map_dumb map = { 0 };
	struct drm_mode_fb_cmd fb = { 0 };
	struct drm_mode_crtc crtc = { 0 };
	struct drm_mode_destroy_dumb destroy = { 0 };
	struct drm_version ver = { 0 };
	char name[32] = { 0 };
	uint32_t *conn_ids, *crtc_ids, conn_id = 0;
	uint8_t *pixels;
	int fd, i, frames = 0, px, py, buttons = 0;
	double start, t;

	fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		die("/dev/dri/card0");

	ver.name = name;
	ver.name_len = sizeof(name) - 1;
	if (drm_ioctl(fd, DRM_IOCTL_VERSION, &ver))
		die("DRM_IOCTL_VERSION");

	/* Resources: ask for the counts, then the ids. */
	if (drm_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res))
		die("GETRESOURCES");
	conn_ids = calloc(res.count_connectors + 1, sizeof(uint32_t));
	crtc_ids = calloc(res.count_crtcs + 1, sizeof(uint32_t));
	res.count_fbs = res.count_encoders = 0;
	res.connector_id_ptr = PTR(conn_ids);
	res.crtc_id_ptr = PTR(crtc_ids);
	if (drm_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res))
		die("GETRESOURCES");
	if (!res.count_crtcs || !res.count_connectors) {
		fprintf(stderr, "drmdemo: no CRTC or connector\n");
		return 1;
	}

	/* First connected connector and its preferred mode. */
	for (i = 0; i < (int)res.count_connectors; i++) {
		memset(&conn, 0, sizeof(conn));
		conn.connector_id = conn_ids[i];
		if (drm_ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn))
			die("GETCONNECTOR");
		if (conn.connection == 1 && conn.count_modes) {
			conn_id = conn_ids[i];
			break;
		}
	}
	if (!conn_id) {
		fprintf(stderr, "drmdemo: no connected display\n");
		return 1;
	}
	modes = calloc(conn.count_modes, sizeof(*modes));
	conn.modes_ptr = PTR(modes);
	conn.count_props = conn.count_encoders = 0;
	if (drm_ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn))
		die("GETCONNECTOR");
	mode = modes[0];
	for (i = 0; i < (int)conn.count_modes; i++)
		if (modes[i].type & DRM_MODE_TYPE_PREFERRED) {
			mode = modes[i];
			break;
		}

	/* A dumb buffer the size of the mode, mapped into our memory. */
	dumb.width = mode.hdisplay;
	dumb.height = mode.vdisplay;
	dumb.bpp = 32;
	if (drm_ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &dumb))
		die("CREATE_DUMB");
	fb.width = dumb.width;
	fb.height = dumb.height;
	fb.pitch = dumb.pitch;
	fb.bpp = 32;
	fb.depth = 24;
	fb.handle = dumb.handle;
	if (drm_ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb))
		die("ADDFB");
	map.handle = dumb.handle;
	if (drm_ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map))
		die("MAP_DUMB");
	pixels = mmap(NULL, dumb.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
	if (pixels == MAP_FAILED)
		die("mmap");

	/* Put it on screen. */
	crtc.crtc_id = crtc_ids[0];
	crtc.fb_id = fb.fb_id;
	crtc.set_connectors_ptr = PTR(&conn_id);
	crtc.count_connectors = 1;
	crtc.mode = mode;
	crtc.mode_valid = 1;
	if (drm_ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crtc))
		die("SETCRTC");

	printf("drmdemo: %s driver, %ux%u@%u, buffer %ux%u pitch %u\n", name,
	       mode.hdisplay, mode.vdisplay, mode.vrefresh, dumb.width, dumb.height, dumb.pitch);
	fflush(stdout);

	open_inputs();
	debug = getenv("DRMDEMO_DEBUG") != NULL;
	px = dumb.width / 2;
	py = dumb.height / 2;
	start = t_start = now();
	while ((t = now() - start) < seconds) {
		int w = dumb.width, h = dumb.height, x, y, phase = (int)(t * 120);
		int sx = px - 24, sy = py - 24;

		if (read_inputs(&px, &py, w, h, &buttons))
			break;
		for (y = 0; y < h; y++) {
			uint32_t *row = (uint32_t *)(pixels + (size_t)y * dumb.pitch);
			for (x = 0; x < w; x++)
				row[x] = 0xff000000u | (((x + phase) & 255) << 16) |
					 (((y + phase / 2) & 255) << 8) | (((x ^ y) >> 2) & 255);
		}
		for (y = sy < 0 ? 0 : sy; y < sy + 48 && y < h; y++) {
			uint32_t *row = (uint32_t *)(pixels + (size_t)y * dumb.pitch);
			for (x = sx < 0 ? 0 : sx; x < sx + 48 && x < w; x++)
				row[x] = buttons ? 0xffff3030u : 0xffffffffu;
		}
		frames++;
	}
	t = now() - start;
	printf("drmdemo: %d frames in %.1f s (%.1f fps), %d input device(s), %d input events\n",
	       frames, t, t > 0 ? frames / t : 0, ninputs, nevents);

	/* Closing the device gives the screen back to the console. */
	munmap(pixels, dumb.size);
	destroy.handle = dumb.handle;
	drm_ioctl(fd, DRM_IOCTL_MODE_RMFB, &fb.fb_id);
	drm_ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
	close(fd);
	return 0;
}
