/*
 * fork() without exec (docs/MMU.md, phase 4). Wasm can't copy a call stack, so a program that calls fork() is
 * linked with WL_FORK=1 (wasm-cc), which runs Binaryen's Asyncify over it: the host (linux-worker.js) unwinds the
 * calling thread's stack into a buffer in the program's memory, the kernel makes a child whose memory is a byte
 * copy, and parent and child each rewind the stack, so each returns from __wl_fork() with its own value.
 *
 * The memory copy is what a real fork makes (stdio buffers, heap, globals), the child is single-threaded.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define FORK_BUF_SIZE (512 * 1024)

/* Read and written by the host: exported as __wl_fork_ctl. */
struct wl_forkctl {
	uint32_t state;   /* 1: this is the child, rewind (set in the child's copy of the memory) */
	int32_t retval;   /* what __wl_fork() returns after the rewind */
	uint32_t sp;
	uint32_t tls;
	uint32_t entry;   /* 0: _start, 1: a thread's entry */
	uint32_t buf;     /* the Asyncify buffer */
	uint32_t size;
};
struct wl_forkctl __wl_fork_ctl __attribute__((visibility("default")));

extern int __wl_fork(struct wl_forkctl *);
extern void __malloc_atfork(int) __attribute__((weak));
extern void __aio_atfork(int) __attribute__((weak));

pid_t fork(void)
{
	long old_tid = syscall(SYS_gettid);
	int r;

	if (!__wl_fork_ctl.buf) {
		void *b = malloc(FORK_BUF_SIZE);
		if (!b) {
			errno = ENOMEM;
			return -1;
		}
		__wl_fork_ctl.buf = (uint32_t)(uintptr_t)b;
		__wl_fork_ctl.size = FORK_BUF_SIZE;
	}
	r = __wl_fork(&__wl_fork_ctl);
	if (r < 0) {
		errno = -r;
		return -1;
	}
	if (r == 0) {
		/*
		 * The child: its thread descriptor still holds the parent's tid, which raise()/abort() would
		 * signal. Replace it (the field is an int in the first words of the descriptor).
		 */
		int *self = (int *)(void *)pthread_self();
		long new_tid = syscall(SYS_gettid);

		for (int i = 0; i < 16; i++)
			if (self[i] == (int)old_tid) {
				self[i] = (int)new_tid;
				break;
			}
	}
	return r;
}
