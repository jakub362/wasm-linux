#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int global = 1;
static int fails;

#define CHECK(c) do { if (!(c)) { printf("  FAIL: %s (line %d)\n", #c, __LINE__); fails++; } } while (0)

static int deep(int n, int *sum)
{
	int local = n * 3;
	if (n == 0) {
		pid_t p = fork();
		if (p == 0)
			_exit(40 + *sum % 50);
		int st = 0;
		waitpid(p, &st, 0);
		return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	}
	*sum += local;
	int r = deep(n - 1, sum);
	return r + (local - n * 3);   /* the locals survive the unwind and rewind */
}

int main(int argc, char **argv)
{
	int st;

	if (argc > 1 && !strcmp(argv[1], "child")) {
		printf("  [exec'd child] hello from exec\n");
		return 7;
	}

	printf("fork basics\n");
	char *heap = malloc(100);
	strcpy(heap, "parent");
	pid_t p = fork();
	if (p < 0) { printf("  FAIL: fork: %s\n", strerror(errno)); return 1; }
	if (p == 0) {
		global = 99;                 /* changes the child's copy only */
		strcpy(heap, "child");
		_exit(global == 99 && !strcmp(heap, "child") && getpid() != getppid() ? 3 : 4);
	}
	CHECK(waitpid(p, &st, 0) == p);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 3);
	CHECK(global == 1);
	CHECK(!strcmp(heap, "parent"));

	printf("pipe between parent and child\n");
	int fd[2];
	CHECK(pipe(fd) == 0);
	p = fork();
	if (p == 0) {
		close(fd[0]);
		write(fd[1], "from child", 10);
		_exit(0);
	}
	close(fd[1]);
	char buf[32] = {0};
	CHECK(read(fd[0], buf, sizeof buf) == 10 && !strcmp(buf, "from child"));
	close(fd[0]);
	waitpid(p, &st, 0);

	printf("fork from a deep call stack\n");
	int sum = 0;
	int r = deep(6, &sum);
	printf("  deep -> %d (sum %d)\n", r, sum);
	CHECK(r == 40 + sum % 50);

	printf("grandchild\n");
	p = fork();
	if (p == 0) {
		pid_t q = fork();
		if (q == 0)
			_exit(21);
		int s2;
		waitpid(q, &s2, 0);
		_exit(WEXITSTATUS(s2) + 1);
	}
	waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 22);

	printf("many forks\n");
	int ok = 0;
	for (int i = 0; i < 12; i++) {
		p = fork();
		if (p == 0)
			_exit(i);
		waitpid(p, &st, 0);
		if (WIFEXITED(st) && WEXITSTATUS(st) == i)
			ok++;
	}
	CHECK(ok == 12);

	printf("setjmp/longjmp across fork\n");
	jmp_buf jb;
	volatile int v = 0;
	if (!setjmp(jb)) {
		p = fork();
		if (p == 0) {
			v = 5;
			longjmp(jb, 1);
		}
		waitpid(p, &st, 0);
		CHECK(v == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 11);
	} else {
		_exit(11);   /* the child, after longjmp */
	}

	printf("fork, then exec\n");
	p = fork();
	if (p == 0) {
		execl("/usr/bin/forktest", "forktest", "child", (char *)0);
		_exit(99);
	}
	waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 7);

	printf("child killed by a signal\n");
	p = fork();
	if (p == 0) {
		raise(SIGTERM);              /* must signal the child, not the parent */
		_exit(0);
	}
	waitpid(p, &st, 0);
	CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);

	printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
	return !!fails;
}
