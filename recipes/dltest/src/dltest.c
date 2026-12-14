#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

int host_counter;
int host_log(const char *s) { printf("  [program] %s\n", s); return 0; }

static int (*add_in_thread)(int, int);
static int thread_result;

static void *thread_main(void *arg)
{
	(void)arg;
	/* A thread started after dlopen: its function table must have the plugin's entries. */
	thread_result = add_in_thread(1, 2);
	return NULL;
}

int main(void)
{
	int ok = 1;
	void *h = dlopen("/usr/lib/dltest/plugin.so", RTLD_NOW);
	if (!h) { printf("FAIL dlopen: %s\n", dlerror()); return 1; }
	int (*add)(int, int) = dlsym(h, "plug_add");
	int *value = dlsym(h, "plug_value");
	int (**fp)(int, int) = dlsym(h, "plug_fp");
	if (!add || !value || !fp) { printf("FAIL dlsym: %s\n", dlerror()); return 1; }
	printf("add(1,2) = %d (expect 8), plug_value = %d (expect 77), host_counter = %d\n", add(1, 2), *value, host_counter);
	ok &= add(1, 2) == 8 && *value == 77;
#define CHECK(c) do { int r_ = !!(c); if (!r_) printf("  check failed: %s\n", #c); ok &= r_; } while (0)
	CHECK((*fp)(10, 20) == 35);                 /* a pointer the module stored in its own data */
	CHECK(*fp == add);                          /* and it equals dlsym's */
	CHECK(dlsym(h, "no_such_symbol") == NULL);
	CHECK(dlerror() != NULL);
	CHECK(dlopen("/nonexistent.so", RTLD_NOW) == NULL);
	CHECK(dlerror() != NULL);
	CHECK(dlsym(RTLD_DEFAULT, "host_log") != NULL);
	CHECK(dlsym(RTLD_DEFAULT, "host_counter") == &host_counter);
	add_in_thread = add;
	pthread_t t;
	pthread_create(&t, NULL, thread_main, NULL);
	pthread_join(t, NULL);
	printf("thread: add(1,2) = %d\n", thread_result);
	ok &= thread_result == 8;
	/* A plugin loaded while a thread already runs, found by that thread through dl*. */
	printf(ok ? "PASS\n" : "FAIL\n");
	return !ok;
}
