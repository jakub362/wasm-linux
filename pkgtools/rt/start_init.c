/*
 * Run constructors (__attribute__((constructor)), C++ static initializers)
 * from libc's startup, like on other Linux systems: after musl has set up TLS,
 * environ, the page size and stdio. The runtime used to call
 * __wasm_call_ctors() itself before _start, which broke constructors that
 * allocate (pixman's set itself up with a malloc() that ran before libc).
 *
 * musl's __libc_start_init() is weak; this one replaces it. The runtime sees
 * __wl_ctors_in_libc and leaves the constructors to us.
 */
extern void __wasm_call_ctors(void);

void __wl_ctors_in_libc(void)
{
}

void __libc_start_init(void)
{
	__wasm_call_ctors();
}
