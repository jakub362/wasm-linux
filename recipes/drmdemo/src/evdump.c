/*
 * evdump: print input events from /dev/input/event* devices.
 *
 *   evdump [seconds]      (default: until Ctrl-C)
 */
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 0;
	struct pollfd pfd[8];
	char names[8][64];
	int n = 0, i, events = 0;
	struct timespec t0, t1;

	for (i = 0; i < 8; i++) {
		char path[32];

		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			continue;
		names[n][0] = 0;
		ioctl(fd, EVIOCGNAME(sizeof(names[n])), names[n]);
		printf("%s: %s\n", path, names[n]);
		pfd[n].fd = fd;
		pfd[n].events = POLLIN;
		n++;
	}
	if (!n) {
		fprintf(stderr, "evdump: no input devices\n");
		return 1;
	}
	fflush(stdout);

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		int left = -1;

		if (seconds > 0) {
			clock_gettime(CLOCK_MONOTONIC, &t1);
			double done = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
			if (done >= seconds)
				break;
			left = (int)((seconds - done) * 1000) + 1;
		}
		if (poll(pfd, n, left) <= 0)
			continue;
		for (i = 0; i < n; i++) {
			struct input_event ev;

			if (!(pfd[i].revents & POLLIN))
				continue;
			while (read(pfd[i].fd, &ev, sizeof(ev)) == sizeof(ev)) {
				if (ev.type == EV_SYN)
					continue;
				printf("event: dev=%d type=%u code=%u value=%d\n", i, ev.type, ev.code, ev.value);
				events++;
			}
		}
		fflush(stdout);
	}
	printf("evdump: %d events\n", events);
	return 0;
}
