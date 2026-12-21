#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int ready, counter;
static void *w(void *a) {
	for (int i = 0; i < 1000; i++) { pthread_mutex_lock(&mu); counter++; pthread_mutex_unlock(&mu); }
	pthread_mutex_lock(&mu); ready++; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu);
	return a;
}
int main(int argc, char **argv) {
	int mode = argc > 1 ? argv[1][0] : 0;
	if (mode == 'b') {
		static unsigned char a[4096] __attribute__((aligned(16))), b[4096] __attribute__((aligned(16)));
		for (int it = 0; it < 100000; it++)
			asm volatile("xor %%rcx,%%rcx\n1: movdqa (%0,%%rcx),%%xmm0\n pxor (%1,%%rcx),%%xmm0\n movdqu %%xmm0,(%1,%%rcx)\n add $16,%%rcx\n cmp $4096,%%rcx\n jne 1b"
				: : "r"(a), "r"(b) : "rcx", "xmm0", "memory");
		printf("b0=%d\n", b[5]);
		return 0;
	}
	if (mode == 'r') { char b[256]; long n = readlink("/proc/self/exe", b, 255); b[n > 0 ? n : 0] = 0; printf("exe=%s n=%ld argv0=%s\n", b, n, argv[0]); return 0; }
	if (mode != 'f') {
	pthread_t t[4];
	for (int i = 0; i < 4; i++) pthread_create(&t[i], 0, w, 0);
	pthread_mutex_lock(&mu);
	while (ready < 4) pthread_cond_wait(&cv, &mu);
	pthread_mutex_unlock(&mu);
	for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
	printf("threads ok counter=%d\n", counter);
	}
	if (mode == 't') return 0;
	pid_t p = fork();
	if (!p) _exit(7);
	int st; waitpid(p, &st, 0);
	printf("fork ok status=%d\n", WEXITSTATUS(st));
	return 0;
}
