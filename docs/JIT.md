# JIT and dynamic loading on Wasm Linux

Wasm can't execute bytes it has written into its own memory, so a JIT here means *generating a Wasm
module* and asking the host (the page's worker) to compile it. The same mechanism is the base for
`dlopen`. The host API (imports of every program, see `pkgtools/rt/imports.txt`):

    int32_t __wl_module_load(const void *bytes, uint32_t len, uint32_t memory_base, int32_t table_base);
    int32_t __wl_module_sym(int32_t handle, const char *name);
    int32_t __wl_module_close(int32_t handle);

- `load` compiles `bytes` and instantiates the module with the program's own memory and function table
  (imports `env.memory`, `env.__indirect_function_table`, `__memory_base`, `__table_base`,
  `__stack_pointer`, the syscall functions). `table_base` -1 appends. Returns a handle or `-errno`.
- `sym` returns the table index of an exported function (it is a valid C function pointer) or the value of
  an exported global (a data address). -1 if there is none.
- Each thread has its own table. A thread that wants to call code another thread loaded repeats the
  `load` with the same bytes (they are in the shared memory) and the same `table_base`.
- Modules with `GOT.*` imports (PIC shared objects) are refused (`-ENOSYS`) for now: that's the next step
  for `dlopen`.

Measured (`jittest`): a generated loop of 10^8 iterations runs in ~77 ms, i.e. at native Wasm speed;
compiling a small module takes well under a millisecond.

## What uses it

1. Blink (x86-64 emulator): translate hot x86 basic blocks to Wasm functions instead of interpreting
   (Steam, x86 binaries).
2. `dlopen`: load a `-fPIC` shared object (needs the GOT imports, a symbol table and the dynamic linker).
3. Engines with a baseline JIT (a JVM's template interpreter, SpiderMonkey's baseline): they emit machine
   code, so they need a Wasm back end; only worthwhile for the interpreter-to-Wasm tier of a few engines.
