/*
 * fdstat PID...: what each open file of a running program is waiting on.
 *
 * For every fd in /proc/PID/fd it takes a duplicate (pidfd_getfd) and prints,
 * without consuming anything: bytes queued to read (FIONREAD) and, for
 * sockets, bytes sent but not yet read by the peer (SIOCOUTQ), plus what a
 * zero-timeout poll() reports. Meant for hung programs: if a socket has data
 * queued and poll() says readable while the program sleeps in poll(), a
 * wakeup was lost; if nothing is queued anywhere, the request was never sent.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_pidfd_getfd
#define SYS_pidfd_getfd 438
#endif
#ifndef SIOCOUTQ
#define SIOCOUTQ 0x5411
#endif

static void show(int pid)
{
	char path[64], link[256];
	int pidfd = syscall(SYS_pidfd_open, pid, 0);
	if (pidfd < 0) {
		printf("pid %d: pidfd_open: %s\n", pid, strerror(errno));
		return;
	}
	snprintf(path, sizeof path, "/proc/%d/fd", pid);
	DIR *d = opendir(path);
	if (!d) {
		printf("pid %d: %s: %s\n", pid, path, strerror(errno));
		close(pidfd);
		return;
	}
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		int fd = atoi(e->d_name);
		char lp[96];
		snprintf(lp, sizeof lp, "%s/%d", path, fd);
		ssize_t n = readlink(lp, link, sizeof link - 1);
		link[n > 0 ? n : 0] = 0;
		if (!strncmp(link, "/", 1) && strncmp(link, "/dev/", 5))
			continue; /* regular files: nothing to wait on */
		int dup = syscall(SYS_pidfd_getfd, pidfd, fd, 0);
		if (dup < 0) {
			printf("pid %d fd %3d %-24s getfd: %s\n", pid, fd, link, strerror(errno));
			continue;
		}
		int inq = -1, outq = -1;
		if (ioctl(dup, FIONREAD, &inq) < 0)
			inq = -1;
		if (!strncmp(link, "socket:", 7) && ioctl(dup, SIOCOUTQ, &outq) < 0)
			outq = -1;
		struct pollfd p = { dup, POLLIN | POLLOUT, 0 };
		int r = poll(&p, 1, 0);
		printf("pid %d fd %3d %-24s inq %6d outq %6d poll %s%s%s%s\n", pid, fd, link, inq, outq,
		       r < 0 ? "error" : "", (p.revents & POLLIN) ? "IN " : "", (p.revents & POLLOUT) ? "OUT " : "",
		       (p.revents & (POLLHUP | POLLERR)) ? "HUP/ERR" : "");
		close(dup);
	}
	closedir(d);
	close(pidfd);
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: fdstat PID...\n");
		return 2;
	}
	for (int i = 1; i < argc; i++)
		show(atoi(argv[i]));
	return 0;
}
