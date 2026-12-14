/* jittest: generate Wasm code at run time, load it with __wl_module_load and call it. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

extern int32_t __wl_module_load(const void *bytes, uint32_t len, uint32_t memory_base, int32_t table_base);
extern int32_t __wl_module_sym(int32_t handle, const char *name);
extern int32_t __wl_module_close(int32_t handle);

static uint8_t buf[512];
static int n;

static void b(int v) { buf[n++] = (uint8_t)v; }
static void sec(int id, const uint8_t *body, int len) { b(id); b(len); memcpy(buf + n, body, len); n += len; }

/* (module (func (export "add") (param i32 i32) (result i32) local.get 0 local.get 1 i32.add)
 *         (func (export "sum") (param i32) (result i32) ;; 0+1+...+(n-1), a loop
 *           (local i32 i32) ... )) */
static int build_module(void)
{
	static const uint8_t type[] = { 2, 0x60, 2, 0x7f, 0x7f, 1, 0x7f, 0x60, 1, 0x7f, 1, 0x7f };
	static const uint8_t func[] = { 2, 0, 1 };
	static const uint8_t exp[] = { 2, 3, 'a', 'd', 'd', 0, 0, 3, 's', 'u', 'm', 0, 1 };
	static const uint8_t code[] = {
		2,
		/* add */ 7, 0, 0x20, 0, 0x20, 1, 0x6a, 0x0b,
		/* sum: locals (i, acc); block { loop { br_if exit (i >= n); acc += i; i++; br loop } } acc */
		0x23, 1, 2, 0x7f,
		0x02, 0x40, 0x03, 0x40,
		0x20, 1, 0x20, 0, 0x4e, 0x0d, 1,        /* local.get i; local.get n; i32.ge_s; br_if 1 */
		0x20, 2, 0x20, 1, 0x6a, 0x21, 2,        /* acc += i */
		0x20, 1, 0x41, 1, 0x6a, 0x21, 1,        /* i++ */
		0x0c, 0, 0x0b, 0x0b,                    /* br 0; end loop; end block */
		0x20, 2, 0x0b,
	};
	n = 0;
	b(0); b('a'); b('s'); b('m'); b(1); b(0); b(0); b(0);
	sec(1, type, sizeof type);
	sec(3, func, sizeof func);
	sec(7, exp, sizeof exp);
	sec(10, code, sizeof code);
	return n;
}

static long ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000L + t.tv_nsec;
}

int main(void)
{
	int len = build_module();
	int h = __wl_module_load(buf, len, 0, -1);
	if (h < 0) { printf("FAIL load: %d\n", h); return 1; }
	int fi = __wl_module_sym(h, "add"), si = __wl_module_sym(h, "sum");
	if (fi < 0 || si < 0) { printf("FAIL sym: %d %d\n", fi, si); return 1; }
	int (*add)(int, int) = (int (*)(int, int))(uintptr_t)fi;
	int (*sum)(int) = (int (*)(int))(uintptr_t)si;
	printf("add(40,2) = %d\n", add(40, 2));
	long t0 = ns();
	int r = sum(100000000);
	long t1 = ns();
	printf("sum(1e8) = %d in %ld ms\n", r, (t1 - t0) / 1000000);
	int ok = add(40, 2) == 42 && r == (int)(100000000LL * 99999999LL / 2);
	if (__wl_module_load("bad", 3, 0, -1) >= 0) ok = 0;   /* garbage must fail, not crash */
	__wl_module_close(h);
	printf(ok ? "PASS\n" : "FAIL\n");
	return !ok;
}
