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

## Blink's path JIT (patches/blink/0004)

Blink's own JIT emits x86-64/aarch64 machine code, so it is off here. The Wasm patch (`blink/wasmjit.c`)
records hot straight-line runs of guest instructions (an instruction reached 16 times starts a path; a
branch, a privileged or serializing instruction, a page boundary or 48 instructions end it) and turns each
into a Wasm function loaded with `WL_MODULE_LOCAL`. The function does for each instruction what the
interpreter does (advance `ip`, set `oplen`, call the instruction's C implementation through the table,
commit a page-overlap stash), minus decoding, opcode lookup and the dispatch loop. Faults work as before
(ip and oplen are exact); anything that invalidates Blink's instruction cache (mprotect, munmap, ...) flushes
the paths. `BLINK_WASMJIT=0` turns it off, `BLINK_WASMJIT_STATS=1` prints what it did at exit.

Measured (`x86bench`: integer loop, sieve, fib): 1450 ms without, 710 ms with, same results (about 2x).
The next step would be translating the common instructions inline (register moves, ALU with lazy flags,
compare-and-branch) instead of calling them, and chaining paths without returning to the dispatch loop.
