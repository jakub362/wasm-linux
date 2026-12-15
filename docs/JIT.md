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

### Inline translation

Register-only integer instructions are not called but translated to Wasm: `mov` (rr, immediate, `movsxd`),
`lea` (base, index, scale, displacement, rip-relative), `add/or/and/sub/xor/cmp/test` (rr, rax-immediate,
group 1 with an immediate), `inc/dec`, `nop`, and the conditional and direct jumps that end a path (`jcc`
with all 16 conditions, `jmp`). 32- and 64-bit operands only; 8- and 16-bit forms, `adc/sbb`, memory
operands, shifts, `push/pop/call/ret` still call the interpreter's implementation. The register file and
flags stay in the Machine, so inline and called instructions mix freely. The flags use the same formulas as
`blink/alu.c` (including its quirk that `inc` leaves AF clear), so the results are bit-identical. `ip` is
advanced once per run of inline instructions instead of once per instruction. `BLINK_WASMJIT_INLINE=0` turns
the inline part off (the path JIT then calls everything).

Test `x86jit`: about 38000 checks of every translated instruction (26 operand values, 32 and 64 bits,
extended registers, all conditions) against a C model of the flags. The model is validated by running the
program natively (`gcc -O1 -o x86jit jit.c`), and the same program runs under Blink with the JIT off, with
the path JIT only and with inline translation: all pass.

Measured (`x86bench`: integer loop, sieve, fib), same results in all three modes:

| interpreter | path JIT, calls only | path JIT with inline |
|---|---|---|
| 1573 ms | 797 ms (2.0x) | 415 ms (3.8x) |

### Memory operands and the stack

`mov`, ALU, `cmp`/`test` with a memory operand (base, index, scale, displacement, rip-relative; 32 and 64
bits), `push`/`pop` (register and immediate), `call rel`, `call reg`, `ret` and `jmp reg` are translated too.
Blink on Wasm has no linear mapping, so the translated code does what `FindPageTableEntry` does: it looks
the page up in `m->tlb`, checks that the entry is valid, user, host-backed, resolved and (for writes) writable,
that the access does not cross a page and that the TLB was not invalidated, and then reads or writes the host
page through `g_hostpages`. Anything else (TLB miss, page crossing, `fs`/`gs`, 16-bit operands) takes the
`else` branch, which calls the interpreter's own implementation of that instruction, so faults and TLB
fills behave exactly as before. `BLINK_WASMJIT_MEM=0` turns this part off.

`x86jit` now also compares every memory form with the equivalent load / register op / store sequence at 16
offsets including page-crossing ones (85876 checks, native and under Blink in all modes: pass), and runs
push/pop/call/ret, `push rsp`/`pop rsp`, `call *reg` and `push; ret` tests.

| interpreter | path JIT, calls only | inline registers | inline + memory + stack |
|---|---|---|---|
| 2314 ms | - | 708 ms (3.3x) | 511 ms (4.5x) |

`shl`/`shr`/`sar` by an immediate or 1 (32/64 bit, register form; flags exactly as `alu.c`, including its OF for counts above 1) and `movzx`/`movsx` from 8/16 bits (register and memory) are inline too; `x86jit` is at 96208 checks. Not yet: shifts by `cl`, rotates, `imul`, `div`, 8/16-bit ALU.

A path whose last branch goes back to its own start now loops inside Wasm (at most 64 rounds per entry, and only
while `m->attention` and `m->invalidated` are clear; `BLINK_WASMJIT_LOOP=0` disables it). Gain on `x86bench` is small
(about 6%): the dispatch is not the main cost any more, the loads and stores of registers and flags are.

Next: keeping registers and flags in Wasm locals across a path (the real remaining cost), `imul`, shifts by `cl`.

## cmovcc, setcc and SSE2 (blink 1.9/1.10)

- `cmovcc Gv,Ev` and `setcc Eb` (registers) use the same condition code evaluation as `jcc`.
- SSE2 with Wasm SIMD (`BLINK_WASMJIT_SSE=0` turns it off): `movups/movupd/movaps/movapd/movdqa/movdqu` (register,
  load, store), `pxor/pand/por/pandn`, `pcmpeqb/w/d`, `pminub`, and `pmovmskb` (register). Memory forms use the
  TLB fast path; the aligned ones (and all legacy-SSE operations with a memory operand) also need a 16-byte aligned
  address, otherwise the interpreter runs the instruction and raises the fault. glibc's string functions are
  built from these.
- A 4 KiB movdqa/pxor/movdqu loop, 100000 times: 3 s with SSE off, 1 s with SSE on (JIT off is slower still).
- The JIT keeps one table per thread and flushes it after `fork()` (a Wasm function table belongs to one instance).
