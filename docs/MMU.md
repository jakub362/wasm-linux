# Separate address spaces ("MMU") for Wasm Linux

Status: phase 1 done (2026-12-14): `kernel.wasm_isolate=1` runs every new program in its own memory.
`systest` passes everything except shared memory between processes (phase 2); BusyBox, figlet, SQLite and
Qt's QProcess (`qprocesstest`) work; a shell loop, `md5sum` and `cat` of 32 MiB and 20 execs take the same
time as without isolation (within the noise of a few runs).

## Goal and constraint

Programs should behave as on Linux with an MMU: one program can't see or corrupt another's memory,
every process has its own address space, and `fork()` works. Programs must not get slower by more
than 5-10%.

WebAssembly has no MMU to drive: a module sees one flat linear memory, with no page tables, no page
faults it can handle and no page protection. Two ways to get separate address spaces anyway:

1. **Translate every access in software** (a compiler pass rewrites each load and store to go
   through a page table). Full MMU semantics, but every memory access costs a few extra
   instructions plus a table load: an estimated 30-150% slowdown. Over budget.
2. **One WebAssembly.Memory per process** (chosen). A process's code runs at full speed in its own
   memory; it simply can't address anything else. The kernel moves data in and out of it.

## Design (option 2)

Today the kernel and every process share one `SharedArrayBuffer`; a program's data, heap and stack
are kernel pages, and user pointers are kernel addresses. With separate memories:

- **Kernel memory**: unchanged; only the kernel (vmlinux) uses it.
- **Process memory**: one shared `WebAssembly.Memory` per `mm_struct` (threads of a process share
  it; a `vfork()` child uses its parent's until it execs). Created when a new mm becomes current at
  `exec` (arch `activate_mm`), dropped when the mm is destroyed. Addresses in it start at 0; the
  first 64 KiB stay unused so NULL dereferences don't hit data.
- **uaccess**: `CONFIG_UACCESS_MEMCPY` goes away for isolated processes. `raw_copy_from_user`,
  `raw_copy_to_user`, `__clear_user` and the futex atomics call into the host, which copies
  between the kernel memory and the current task's process memory (each task runs on its own
  worker, so "the current process memory" is a per-worker variable).
- **mmap** (`mm/nommu.c`): for an isolated mm, private anonymous and private file mappings get an
  address range in the process memory (first fit over the mm's VMAs, growing the memory as needed)
  instead of kernel pages; contents are zeroed or read into place through uaccess. These regions
  never enter the global nommu region tree (their addresses are per process).
- **exec** (`fs/binfmt_wasm.c`): the module bytes are read into a kernel buffer (the host compiles
  each new thread's instance from it), data+bss and the stack are mmaps in the process memory.
- **Runtime** (`web/linux-worker.js`, `web/linux.js`): a registry mm id -> Memory on the main
  thread; a new task gets its mm's Memory; user modules are instantiated with it; the uaccess host
  functions above.
- **/proc/PID/cmdline, ptrace, process_vm_readv** read another process's memory: a host call with
  that mm's Memory, or, at first, nothing (cmdline is kept in the kernel at exec).

What changes for a program: nothing; its code is the same `.wasm`, linked as today.

## Shared memory (phase 2)

`MAP_SHARED` mappings (Wayland `wl_shm` pools in memfds, SysV shm, DRM dumb buffers) must show the
same bytes in several memories. Wasm can't map one buffer into two memories, so the kernel keeps
the shared object in kernel memory and copies: from a process into the object when that process
makes a system call that can hand the data to someone else (socket and pipe writes, futex wakes,
`msync`, `munmap`, DRM page flips), and from the object into a process when it makes a system call
that can receive (socket and pipe reads, `poll` returns, futex waits). That matches how Wayland and
DRM use shared memory (draw, then send a message). Lock-free data structures shared between
processes (rare outside audio servers) won't work this way.

## fork (phase 4)

`clone(CLONE_VM | CLONE_VFORK)` + `exec` keeps working as now. A real `fork()` (no exec) needs the
child's memory (copy the Memory) and its call stack. Wasm can't copy a call stack, so programs that
fork without exec are built with Binaryen's Asyncify (only those programs pay for it).

## Limits found

- Chrome allows about **124 shared Wasm memories per tab** (each reserves ~8 GiB of address space
  for its guard regions, whatever its declared maximum). So at most ~120 isolated processes at a
  time; beyond that a new process falls back to the shared kernel memory (today's mode).
- Memories of dead processes are freed by the garbage collector, not at once; a pool of reusable
  memories avoids running out during bursts of short-lived processes.

## Phases

1. (done) Isolated memory for programs that don't use `MAP_SHARED` (`kernel.wasm_isolate` sysctl or
   `wasm_isolate=1` boot parameter, off by default): uaccess, mmap/munmap/mremap, exec, threads,
   signals, futexes, `/proc/PID/cmdline`. Test: `systest`, BusyBox, figlet, sqlite, `qprocesstest`.
2. `MAP_SHARED` by copying at system calls; memfd, shm, DRM dumb buffers.
3. KWin, Wayland clients and Plasma isolated; isolation on by default.
4. `fork()` without exec (Asyncify), `/proc/PID/mem`, `process_vm_readv`.
