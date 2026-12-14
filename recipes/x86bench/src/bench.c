#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static long ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int main(int argc, char **argv)
{
	long t0 = ms();
	/* integer loop */
	unsigned long x = 1, sum = 0;
	for (long i = 0; i < 6000000; i++) { x = x * 6364136223846793005UL + 1442695040888963407UL; sum += x >> 33; }
	long t1 = ms();
	/* sieve */
	enum { N = 1000000 };
	char *s = malloc(N + 1);
	memset(s, 1, N + 1);
	int primes = 0;
	for (long i = 2; i <= N; i++)
		if (s[i]) { primes++; for (long j = i * 2; j <= N; j += i) s[j] = 0; }
	long t2 = ms();
	int f = fib(27);
	long t3 = ms();
	printf("loop %lu (%ld ms), primes %d (%ld ms), fib %d (%ld ms), total %ld ms\n", sum, t1 - t0, primes, t2 - t1, f, t3 - t2, t3 - t0);
	return 0;
}
