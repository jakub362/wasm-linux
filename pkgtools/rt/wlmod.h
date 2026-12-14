/* Loading Wasm modules into a running program (dlopen, JIT). See docs/JIT.md. */
#ifndef WLMOD_H
#define WLMOD_H
#include <stddef.h>

/* The module is only for this thread (not repeated in threads started later). Nothing is logged: use it for
 * generated code that one thread owns. */
#define WL_MODULE_LOCAL 1

/* Load a module (a Wasm binary, possibly with a dylink.0 section). Its data goes into memory this function
 * allocates, its table entries after the program's. Imports are resolved against what the program (it must be
 * linked with WL_DYNAMIC=1) and earlier modules export. Returns 0 and the module's id, or -errno. */
int wl_module_load(const void *bytes, size_t len, int flags, int *id);

/* The address of a variable, or the function pointer of a function the module exports; NULL if there is none. */
void *wl_module_sym(int id, const char *name);

/* Make this thread's function table match the process's (modules loaded by other threads). dlopen and
 * wl_module_* do it; call it in a thread that was already running before a module was loaded and gets a pointer
 * to its code some other way. */
void wl_module_sync(void);

#define WL_MODULE_ANY (-1)  /* wl_module_sym: the program and every module */
#endif
