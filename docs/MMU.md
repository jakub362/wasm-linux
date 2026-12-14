# Separate address spaces ("MMU") for Wasm Linux

Status: phases 1-4 done (2026-12-14): every new program runs in its own memory (`kernel.wasm_isolate`,
default 1). `systest` passes everything except the two known gaps (dlopen, memfd sealing); BusyBox, figlet,
SQLite, Qt's QProcess, tinywl and Qt on Wayland, KWin, Plasma and Konsole work isolated; a shell loop,
`md5sum` and `cat` of 32 MiB and 20 execs take the same time as without isolation (within the noise of a
few runs). `fork()` without exec (programs built with `WL_FORK=1`), `/proc/PID/mem` and `process_vm_readv/writev` work too.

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

## Shared memory (phase 2, done)

`MAP_SHARED` mappings (Wayland `wl_shm` pools in memfds, SysV shm, DRM dumb buffers) must show the
same bytes in several memories. Wasm can't map one buffer into two memories, so the object stays in
kernel memory (its address comes from the file's `get_unmapped_area`, as for any nommu shared mapping)
and each isolated process has a copy in its own memory (`do_mmap_wasm_shared()` in `mm/nommu.c`), plus
a *shadow*: what the copy and the object looked like at the last merge. A merge
(`wasm_shared_sync()`, `arch/wasm/kernel/uaccess.c`) compares word by word: a word the process changed
goes to the object (and the shadow); a word that changed in the object comes to the process; if both
changed, the process wins. Two processes that write different parts of one object therefore don't
overwrite each other's work. The merge itself is a multi-memory Wasm module with SIMD (`docs/sync.wat`,
embedded in `web/linux-worker.js`); 8 MB take about 2 ms when nothing changed.

Merges happen at system calls that can hand data on or take it in (`wasm_shared_sync_hook()`, called
around every system call of a process that has shared mappings):

- before: socket sends, writes to pipes/sockets/devices and to files someone has mapped, `futex` on a
  process-shared futex, `msync`, `munmap`, `mremap`, DRM ioctls, `exit`;
- after: socket receives, reads that returned data, `poll`/`epoll`/`select` that returned events, writes
  to mapped files (to see what the file holds now), `futex`, `wait`.

That matches how Wayland and DRM use shared memory (draw, then send a message; receive a message, then
read). Lock-free data structures shared between processes (rare outside audio servers) won't work this
way. A read-only shared mapping of a file nobody has open for writing is just a private copy.

## fork (phase 4, done)

`clone(CLONE_VM | CLONE_VFORK)` + `exec` still works as before. A real `fork()` (no exec) needs the child's
memory and its call stack. Wasm can't copy a call stack, so programs that call `fork()` are linked with
`WL_FORK=1` (`pkgtools/wasm-cc`), which runs Binaryen's `wasm-opt --asyncify` over the result; only those
programs pay for it (set `WASM_OPT` or have `wasm-opt` in PATH; compact imports are disabled, since Chrome
rejects them). The pieces:

- **libc** (`pkgtools/rt/fork.c`): `fork()` calls the host import `__wl_fork(&__wl_fork_ctl)`, with a 512 KiB
  Asyncify buffer from `malloc`. In the child it fixes the tid cached in the thread descriptor.
- **Host** (`web/linux-worker.js`, `fork_driver`): `__wl_fork` starts an Asyncify unwind, the entry function
  returns, and the host makes the child with `clone(SIGCHLD)`. Before that the control block (state=child) is
  written, so the child's copy of the memory knows what it is. Then the parent rewinds from its buffer and
  `fork()` returns the pid.
- **Kernel** (patches 0011-0012, `mm/nommu.c`): `dup_mmap()` copies every VMA to the same addresses
  (shadows of wasm-shared mappings are copied, files get a reference) and calls `wasm_user_dup`; the host
  gives the new mm a Memory that is a byte copy of the parent's (registered with `register_mm`).
- **Child start**: a fresh instance of the same module starts at the entry function in rewind mode, skipping
  constructors, and `fork()` returns 0 in it. The call stack's locals, `setjmp` buffers and the heap are
  all there, because they live in the copied memory or in the Asyncify buffer.

Tested by `forktest` (exit statuses, isolation of memory, a pipe between parent and child, a deep call stack,
grandchildren, 12 forks in a row, `setjmp`/`longjmp` across fork, fork then exec, a signal to the child).

Limits: only the calling thread exists in the child (as in POSIX, but nothing runs `pthread_atfork`
handlers' locks specially); mappings of `MAP_SHARED` are copied, not shared with the parent; the child uses
a second Wasm memory (see the limit below).

## /proc/PID/mem and process_vm_readv/writev

Both go through `access_remote_vm()`, which reaches into the target's own Wasm memory (`wasm_user_access_remote`).
`/proc/PID/mem` is the stock procfs code. `process_vm_readv/writev` (patch 0013, `mm/nommu.c`) use a page-sized
bounce buffer because the stock `mm/process_vm_access.c` pins pages and needs an MMU; permission is
`ptrace_may_access` as usual, flags must be 0, a range that leaves the target's mappings gives a short
transfer or EFAULT. `access_remote_vm()` now also refuses an address below the found VMA's start. Test: `memtest`
(fork child and exec'd process, read, write, bad ranges, bad pid and flags).

## Limits found

- Chrome allows about **124 shared Wasm memories per tab** (each reserves ~8 GiB of address space
  for its guard regions, whatever its declared maximum). So at most ~120 isolated processes at a
  time; beyond that a new process falls back to the shared kernel memory (today's mode).
- Memories of dead processes are freed by the garbage collector, not at once; a pool of reusable
  memories avoids running out during bursts of short-lived processes.

## Phases

1. (done) Isolated memory for programs that don't use `MAP_SHARED` (`kernel.wasm_isolate` sysctl or
   `wasm_isolate=1` boot parameter; at first off by default): uaccess, mmap/munmap/mremap, exec, threads,
   signals, futexes, `/proc/PID/cmdline`. Test: `systest`, BusyBox, figlet, sqlite, `qprocesstest`.
2. (done) `MAP_SHARED` by merging at system calls; memfd, shm, DRM dumb buffers. Test: `systest`
   (shm-processes, shm-socket, shm-grow, memfd, sysv-shm), tinywl, Qt on Wayland.
3. (done) KWin, Wayland clients and Plasma isolated; isolation on by default (`wasm_isolate=1`).
4. (done) `fork()` without exec (Asyncify, `WL_FORK=1`), `/proc/PID/mem`, `process_vm_readv/writev`.
