# JIT, dlopen and threads

Wasm can't execute bytes it has written into its own memory, so a JIT here means *generating a Wasm
module* and asking the host (the page's worker) to compile it. The same mechanism is `dlopen`.

## C API (`pkgtools/rt/wlmod.h`, `dlfcn.h`)

    int   wl_module_load(const void *bytes, size_t len, int flags, int *id);  /* flags: WL_MODULE_LOCAL */
    void *wl_module_sym(int id, const char *name);   /* function pointer or variable address */
    void  wl_module_sync(void);
    void *dlopen(path, flags); dlsym(handle, name); dlclose(handle); dlerror();

`wl_module_load` takes any Wasm module (a PIC shared module with a `dylink.0` section, or plain generated
code). Its data goes into memory it allocates, its table entries after the program's. A function pointer
from `wl_module_sym` is a table index, valid in every thread. `dlopen` reads the file, loads the
libraries it needs first (the `needed` list of `dylink.0`, searched next to the file and in `/usr/lib`),
then the module. `dlclose` only counts: memory and table entries stay (code may hold pointers).

## Building

- A plugin: `WL_PLUGIN=1 wasm-cc -o plugin.so plugin.c` (a shared module, no libc, no start code; it
  imports everything it doesn't define).
- The program that loads plugins: `WL_DYNAMIC=1` (exports every symbol it defines so that plugins can import
  it). A plugin can only use libc functions the program already contains (the unused ones are not linked).
- A JIT needs neither.

## How it works

1. `__wl_module_info` (host) validates the module, reads `dylink.0` (memory and table size, alignment),
   checks every import can be resolved (`env.f` functions, `GOT.mem.v` variables, `GOT.func.f` functions
   whose address it takes: against the program's and earlier modules' exports) and lists the `GOT.func`
   names.
2. `wlmod.c` decides where the module goes and appends entries to a **log** in the process's shared
   memory (`__wl_modlog`): `load` (bytes, memory base, table base), `bind` (a function's table index),
   `gotfunc` (a table slot for a function someone takes the address of).
3. `__wl_module_sync` (host) replays the entries this thread hasn't seen. Each thread (Worker) has its own
   function table, so every thread replays the log: when it starts (the host reads `__wl_modlog` from the
   program's exports), and when the program calls `wl_module_sync()`/`dlopen`/`dlsym`. All threads end up
   with the same table indices, so function pointers work everywhere. A thread that was already running
   when a module was loaded and gets a pointer to its code without calling `dl*` must call
   `wl_module_sync()` first.
4. The thread that loaded the module runs its relocations (`__wasm_apply_data_relocs`) and constructors once.

`WL_MODULE_LOCAL`: nothing is logged and only this thread has the module. For generated code that one
thread owns (a JIT), no log limit (8192 entries) applies.

Limits: no TLS in modules, no unloading, a library's undefined symbol is an error at `dlopen` (no lazy
binding), a function pointer to a program function taken by a module may differ from the program's own
pointer to it unless the program has it in its table.

Tests: `jittest` (generated code: 10^8-iteration loop in ~100 ms, native Wasm speed), `dltest`
(plugin with constructor, imports from the program, a variable, a pointer in its data, `RTLD_DEFAULT`,
a thread started after `dlopen`).

## What uses it

1. Blink (x86-64 emulator): translate hot x86 basic blocks to Wasm functions instead of interpreting.
2. Everything that needs `dlopen`: Qt/KDE plugins (instead of linking them statically), Java's native
   libraries, Firefox, LibreOffice's UNO components.
