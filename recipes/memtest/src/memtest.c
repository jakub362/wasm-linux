#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("  FAIL: %s (line %d, errno %d)\n", #c, __LINE__, errno); fails++; } } while (0)

/* data in the child, found by address */
static char secret[64] = "secret-in-child";
static char big[10000];

int main(int argc, char **argv)
{
	int up[2], down[2];

	if (argc > 1 && !strcmp(argv[1], "exec")) {
		/* a program started by exec (no fork): tells its parent where its data is */
		printf("%p\n", (void *)secret);
		fflush(stdout);
		getchar();
		return 0;
	}

	for (int i = 0; i < (int)sizeof big; i++)
		big[i] = (char)(i * 7);
	CHECK(pipe(up) == 0 && pipe(down) == 0);

	pid_t p = fork();
	if (p == 0) {
		/* the child's copy of the memory has its own secret */
		strcpy(secret, "child-private");
		char c;
		write(up[1], "r", 1);          /* ready */
		read(down[0], &c, 1);          /* wait for the parent */
		_exit(strcmp(secret, "patched-by-parent") == 0 && big[5] == 'X' ? 0 : 3);
	}
	char c;
	read(up[0], &c, 1);

	printf("/proc/PID/mem\n");
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/mem", p);
	int fd = open(path, O_RDWR);
	CHECK(fd >= 0);
	char buf[64] = {0};
	CHECK(pread(fd, buf, 13, (off_t)(unsigned long)secret) == 13);
	CHECK(!strcmp(buf, "child-private"));
	printf("  read: %s\n", buf);
	CHECK(pread(fd, buf, 4, 0x7fffff00) <= 0);              /* nothing mapped there */

	printf("process_vm_readv\n");
	char out[10000];
	struct iovec l[2] = {{out, 5000}, {out + 5000, 5000}};
	struct iovec r[1] = {{big, 10000}};
	ssize_t n = process_vm_readv(p, l, 2, r, 1, 0);
	CHECK(n == 10000);
	CHECK(!memcmp(out, big, 10000));
	/* a remote range that runs into unmapped memory: error or a short read, not a crash */
	struct iovec bad[1] = {{(void *)0x7fffff00, 100}};
	struct iovec l1[1] = {{out, 100}};
	CHECK(process_vm_readv(p, l1, 1, bad, 1, 0) < 100);
	CHECK(process_vm_readv(99999, l1, 1, r, 1, 0) == -1 && errno == ESRCH);
	CHECK(process_vm_readv(p, l1, 1, r, 1, 1) == -1 && errno == EINVAL);

	printf("process_vm_writev and /proc/PID/mem write\n");
	char patch[] = "patched-by-parent";
	struct iovec lw[1] = {{patch, sizeof patch}};
	struct iovec rw[1] = {{secret, sizeof patch}};
	CHECK(process_vm_writev(p, lw, 1, rw, 1, 0) == (ssize_t)sizeof patch);
	CHECK(pwrite(fd, "X", 1, (off_t)(unsigned long)&big[5]) == 1);
	close(fd);
	CHECK(!strcmp(secret, "secret-in-child"));              /* our own copy is untouched */

	write(down[1], "g", 1);
	int st;
	waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);           /* the child saw both patches */

	printf("exec'd process (no fork)\n");
	int pin[2], pout[2];
	CHECK(pipe(pin) == 0 && pipe(pout) == 0);
	p = fork();
	if (p == 0) {
		dup2(pin[0], 0);
		dup2(pout[1], 1);
		execl("/usr/bin/memtest", "memtest", "exec", (char *)0);
		_exit(99);
	}
	char line[64] = {0};
	read(pout[0], line, sizeof line - 1);
	unsigned long addr = strtoul(line, 0, 16);
	snprintf(path, sizeof path, "/proc/%d/mem", p);
	fd = open(path, O_RDONLY);
	memset(buf, 0, sizeof buf);
	CHECK(fd >= 0 && pread(fd, buf, 15, (off_t)addr) == 15 && !strcmp(buf, "secret-in-child"));
	close(fd);
	write(pin[1], "\n", 1);
	waitpid(p, &st, 0);

	printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
	return !!fails;
}
