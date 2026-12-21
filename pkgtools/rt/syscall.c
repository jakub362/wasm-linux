/*
 * syscall() for languages that can't use <unistd.h>: musl's macro there counts the arguments and passes the count
 * first, so the plain symbol "syscall" has another signature (Rust's libc crate, rust/patches). Six arguments are
 * always passed; the kernel uses as many as the syscall takes (kernel patch 0014).
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <unistd.h>

long __wl_syscall(long n, ...)
{
	long a[6];
	va_list ap;
	va_start(ap, n);
	for (int i = 0; i < 6; i++)
		a[i] = va_arg(ap, long);
	va_end(ap);
	return syscall(n, a[0], a[1], a[2], a[3], a[4], a[5]);
}
