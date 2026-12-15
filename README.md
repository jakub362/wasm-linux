# Wasm Linux

The real Linux kernel compiled to WebAssembly, running in a browser tab with no CPU
emulation, plus `pkg`, a package manager with two ways to run software:

| Mode | What it is | Status |
|------|------------|--------|
| `native` (default) | Apps are compiled to WebAssembly and run directly on the Wasm kernel. | Working |
| `qemu` | Apps that can't be compiled to Wasm ship as x86-64 Linux binaries. The kernel recognises them (binfmt_misc) and runs them in the Blink x86-64 emulator (a native Wasm program). | Working (static x86-64 programs, glibc or musl) |

On-device compiling: `pkg install cc`, then `cc hello.c -o hello`. The compiler is clang/lld 21 compiled to
WebAssembly (YoWASP), running in the browser next to the VM; `cc` inside Linux reaches it through a small bridge
(`__wl_host_call`) added to the runtime.

Screen and input: the kernel has a DRM/KMS display (`/dev/dri/card0`, `/dev/fb0`) and evdev input
(`/dev/input/event*`) wired to the page. The Screen tab shows what programs draw, and mouse, touch and keyboard
on it go to the kernel. This is step 1 on the road to KDE Plasma (see below).

Desktop plumbing: threads, Unix sockets with fd passing, shared memory between processes (memfd, `/dev/shm`,
System V), epoll/eventfd/timerfd/signalfd, inotify, flock and 127.0.0.1 networking all work. `pkg install systest`
checks them (step 2 of the KDE road).

Separate address spaces ("MMU", `docs/MMU.md`): every program runs in a WebAssembly memory of its own, so it
can't read or overwrite another process's memory, and each process has its own address space from 0. On by
default; `wasm_isolate=0` on the kernel command line (or `echo 0 > /proc/sys/kernel/wasm_isolate`) turns it
off. The program's code runs at full speed (no measurable difference); the kernel copies data in and out of
it, and merges shared memory (memfd, shm, DRM buffers, Wayland's `wl_shm`) at system calls. Terminal programs,
Qt, Wayland clients, KWin, Plasma and Konsole all run this way (`systest` passes everything but the two known
gaps). Phase 4, a real `fork()` without exec, works too for programs built with `WL_FORK=1` (Asyncify; `docs/MMU.md`).

Wayland: libwayland, wlroots and the stack under it (libdrm, pixman, libinput, xkbcommon, libseat...) are
compiled to Wasm. `pkg install tinywl wl-demo`, open the Screen tab, run `startwl`: the tinywl compositor takes
over the screen and shows the wl-demo window, which follows the mouse and keyboard (step 3 of the KDE road).

Qt 6: Qt 6.12.1 (Core, Gui, Widgets, Network, Xml, Concurrent) is compiled to Wasm with LLVM's libc++ and
WebAssembly exceptions, software rendering, its Wayland platform plugin and the DejaVu fonts.
`pkg install tinywl qt-demo`, open the Screen tab, run `startwl qt-demo`: a Qt Widgets window (button, text
field, slider, animated drawing) opens in tinywl (step 4 of the KDE road).

Built on [linux-wasm](https://github.com/joelseverin/linux-wasm) by Joel Severin
(Linux 7.0, LLVM 18, musl 1.2.5, BusyBox 1.36.1).

## Quick start

```bash
./build.sh all      # first run: 1-3 hours (most of it is LLVM)
./build.sh serve    # then open http://127.0.0.1:8000 in Chrome or Edge
```

Inside the browser Linux:

```
pkg list                 # packages in the repo
pkg install figlet       # install one
figlet Hello
pkg doctor               # status of both modes
```

## Layout

```
build.sh                  fetch + build everything, assemble the website
kernel/wasm-linux.config         kernel options added on top of the wasm32_nommu defconfig
kernel/patches/           kernel fixes (applied with git am)
docs/MMU.md               separate address spaces (a memory per process): design and status
patches/busybox/          BusyBox fixes
rootfs/                   files added to the system image (init, pkg, runner, profile)
pkgtools/pkg-build        builds recipes into packages on the build machine
pkgtools/wasm-cc          C compiler wrapper for Wasm Linux apps
recipes/<name>/recipe     package recipes
web/                      website (index.html, runtime, display worker, Cloudflare Pages _headers)
patches/musl, patches/llvm fixes to the port's musl and to wasm-ld (applied by build.sh)
test/                     headless Chrome tests (puppeteer-core): boot-test.mjs, display-test.mjs,
                          wayland-test.mjs, qt-test.mjs; serve.py (threaded local server with the
                          COOP/COEP headers)
```

## Packages and recipes

A recipe is a bash file:

```bash
name=figlet
version=2.2.5
mode=native            # native | qemu
desc="Big ASCII-art letters"
depends=""             # comma separated
source="git+https://github.com/cmatsuoka/figlet.git#2.2.5"   # or "https://...tar.gz|<sha256>"

build() {
	make figlet CC="$CC" LD="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
}

package() {
	install -Dm755 figlet "$pkgdir/usr/bin/figlet"
}
```

`./build.sh packages` compiles every recipe (`mode=native` recipes get the Wasm
toolchain in `$CC`, `mode=qemu` recipes get `$X86_CC`), checks that the binaries have
the right format, and packs the repo into `pkg-repo.cpio.gz`. The website loads it
together with the system image, so `pkg install` works offline in the browser.

Packages are `.pkg` files (gzip tar of the files to install). `INDEX` lines are
`name|version|mode|size|file|depends|description`.

Libraries: a recipe with `kind=lib` installs headers, static libraries and `.pc` files into the staging
sysroot `out/deps` (prefix `/usr`) that later builds compile against, and only becomes a package if
`package()` puts runtime files (data) into `$pkgdir`. `makedepends="a b"` builds those recipes first.
Helpers: `wl_meson [options]` (configure + build with a generated meson cross file), `wl_meson_install`,
`wl_configure` (autotools), `wl_host_meson` (tools for the build machine, like `wayland-scanner`, into
`out/host`), `wl_cmake [options]` and `wl_cmake_install` (CMake with a generated toolchain file). Everything
is linked statically: there is no dynamic loader yet. `pkg-build all` keeps libraries that are built already
at the same version (Qt takes about an hour on 2 cores); `WL_REBUILD_LIBS=1` rebuilds them too.

`wasm-cc` checks every program it links: the linker wrapper turns undefined symbols into imports, so a
missing function used to show up only when the program was loaded, and configure scripts thought every
function they looked for existed. Now anything the runtime doesn't provide (`pkgtools/rt/imports.txt`) is a
link error.

## Fixes in this build

These go on top of linux-wasm and are worth sending upstream:

1. **Kernel, `fs/binfmt_wasm.c`:** every process had an 8 KiB stack, and the brk
   heap was the same memory. musl's malloc takes its metadata pages with brk, so
   programs overwrote their own stack once they allocated memory and died with
   SIGILL (for example awk with 20,000 array entries, or a 7 KB shell script).
   Now brk can't grow (libc falls back to mmap) and the stack is 256 KiB.
2. **BusyBox hush:** `$(...)` and backticks called musl's `vfork()`, which aborts on
   Wasm. They now use `clone(CLONE_VM|CLONE_VFORK)` like pipelines already did.
   Big here-documents got the same change.
3. **Kernel config:** `CONFIG_BINFMT_MISC=y` for the x86-64 hook.
4. **Kernel, `mm/nommu.c`:** mapping the same file pages twice with a different length hit `BUG()` in
   `add_nommu_region()` (kernel panic). It now falls back to a private copy.
5. **BusyBox:** the gzip transformer's clone() argument array was one slot short (tar -z failed), and
   re-executed hush children sourced /etc/profile into `$(...)` output.
6. **Blink:** address-space probing and file mappings adapted to a NOMMU host (`patches/blink`).
7. **Blink, `argv.c`:** `%rdx` at program entry held a pointer to the program path (a Cosmopolitan
   convention). The x86-64 ABI uses `%rdx` for an atexit() function, so glibc 2.39+ programs registered the
   path string as an exit handler and crashed when main() returned. Only APE programs get the path now.
8. **Kernel, `arch/wasm`:** a CPU only handled its interrupts (wakeup IPIs, its timer) while idle. A busy
   process kept every other task woken onto its CPU waiting until it blocked, and got no time slicing.
   Pending interrupts are now taken on every syscall return (`kernel/patches/0004`). A program that loops
   without any syscall still can't be preempted; that needs code instrumentation, which comes with fork.
9. **Kernel config:** devtmpfs, so device nodes (`/dev/dri/card0`, `/dev/input/event*`) appear by themselves.
   `/dev/null` used to be a regular file.
10. **App sysroot:** the Linux uapi headers (`linux/`, `drm/`, `asm/`...) were missing, so nothing that talks
    to the kernel directly (libdrm, Wayland, Qt) could compile. `wasm-cc` and the on-device `cc` now see them.
11. **Kernel config:** no networking at all, so no Unix sockets (Wayland, D-Bus), no memfd, no flock, no
    inotify, no System V IPC. All on now, plus IPv4 for 127.0.0.1 (`/init` brings up `lo`).
12. **Kernel, `fs/ramfs` (NOMMU):** `memfd_create()` failed with EFBIG (`get_order(0)` for the new empty
    file). And a shared mapping needs physically contiguous pages, so a file that grew or was written with
    `write()` could not be mapped shared (Wayland shm pools that grow, font and icon caches). Such a file is
    now moved into one contiguous block when it is mapped, if nobody has it mapped yet (`kernel/patches/0005`).
13. **Kernel, `ipc/shm.c` (NOMMU):** `shmat()` failed with ENODEV; the shm file didn't pass on its backing
    file's mmap capabilities.
14. **Kernel, `mm/nommu.c`:** `mremap(MREMAP_MAYMOVE)` couldn't grow a mapping past its block; private
    anonymous mappings now move (new mapping, copy, unmap).
15. **Kernel, `arch/wasm`:** the clock started at 1970; it now starts at the browser's time. The biggest
    contiguous block was 4 MiB, so a single 1920x1080 image buffer couldn't be allocated; now 128 MiB.
16. **Kernel, `arch/wasm`:** every process and thread got a CPU of its own, and `fork`/`pthread_create`
    failed with EAGAIN at about 60 tasks system-wide. Bringing up each CPU cost about 300 ms and several
    browser threads. Now at most `wasm_user_cpus=` CPUs (twice the device's cores, 8 to 48) are used for
    user tasks and later tasks share the least busy one (`kernel/patches/0006`). 200 threads at once work.
17. **`/init`:** the kernel starts init without `PATH`, `/dev/pts` (terminal emulators) and `/dev/shm`
    weren't mounted.
18. **Runtime:** constructors (`__attribute__((constructor))`, C++ static initializers) ran before `_start`,
    so before musl had set up malloc, environ and stdio. pixman's constructor allocates, so every pixman
    composite failed ("No composite function found"). They now run from libc's startup like on other
    systems (`pkgtools/rt/start_init.c`); older programs keep the old behaviour.
19. **Toolchain:** programs are linked as shared modules, where variables a program defines itself (e.g.
    libwayland's `wl_*_interface`) were imported through `GOT.mem` for a dynamic linker that doesn't exist,
    and the program crashed at load. `wasm-cc` and the on-device `cc` link with `-Bsymbolic`.
20. **Toolchain:** undefined functions and variables are link errors now (see above); `--start-group`,
    `--end-group` and `--version-script`, which `wasm-ld` doesn't support and doesn't need, are dropped.
21. **Toolchain:** `wl_setjmp.h`, which `wasm-cc` puts in front of every source file, included
    `<setjmp.h>`. That fixed libc's feature macros before the file's own `#define _DEFAULT_SOURCE`, so
    `struct sigaction` vanished in wlroots. It includes nothing now.
22. **tinywl:** started its startup program with `fork()`, which needs an MMU; it uses `posix_spawn()`.
23. **libffi:** there is no port for this target. `recipes/libffi` is a small replacement for what
    libwayland needs: calls with up to 24 arguments of 32 bits each (Wasm calls through a function pointer
    only if the type matches exactly, so it picks a call of the right shape).
24. **musl, `__clone` (Wasm port):** `pthread_create()` passes `CLONE_SETTLS | CLONE_PARENT_SETTID |
    CLONE_CHILD_CLEARTID`, but the port read the thread pointer and the tid address only with
    `CLONE_CHILD_SETTID`. Every thread started with `pthread_self() == 0`, and when it finished musl took it
    for the last thread and called `exit(0)`: the program ended quietly with status 0 (`patches/musl/0001`).
    systest's thread checks passed by mistake; a check now only passes if the test function returns.
25. **musl, thread-local storage (Wasm port):** LLVM keeps a thread's `_Thread_local` variables in one block
    that `__tls_base` points at, and a new thread's block was its `struct pthread`. Any thread-local variable
    past the first overwrote thread fields (libc++abi has some; `pthread_join()` hung). Each thread now gets
    its own block, filled from the program's TLS image (`patches/musl/0002`).
26. **wasm-ld, `-Bsymbolic`:** in a shared module, weak definitions (every inline function and template in
    C++) stayed imports and exports even with `-Bsymbolic`: 669 undefined symbols in a C++ hello world. They
    bind locally now (`patches/llvm/0001`).
27. **libc++abi 18 on Wasm:** `__cxa_init_primary_exception` takes a `void *(*)(void *)` destructor there, but
    libc++ declared `void (*)(void *)` and didn't compile (`recipes/libcxx/0001`).
28. **Runtime:** a new thread (or vfork child) ran `__wasm_apply_data_relocs` again when it started, which
    reset every pointer variable the program had changed since startup. Only the first instance does now.
29. **musl, `__unmapself` (Wasm port):** a detached thread that finished called `abort()` (the generic version
    switches stacks with `CRTJMP`). Qt creates every QThread detached. Wasm doesn't need the switch
    (`patches/musl/0004`).
30. **musl, thread stacks (Wasm port):** `__clone` handed new threads a stack aligned to 4 bytes, not the 16
    the ABI wants. Code compiled for an aligned stack then used some locals at the wrong place: a Qt thread
    posting an event unlocked a mutex 36 bytes away from the one it had locked, and the next lock hung
    (`patches/musl/0005`). Found by logging a stack for every blocking syscall of the program.
31. **musl, `__dlsym_time64` (Wasm port):** `<dlfcn.h>` redirects `dlsym` to it on 32-bit targets with
    64-bit `time_t`, and the port didn't define it (`patches/musl/0003`).
32. **wasm-ld, weak undefined symbols:** in a `-Bsymbolic` shared module (our whole program) they became
    imports nobody provides, like `if (&weak_function)` checks in Qt. They're null now, as in an executable
    (`patches/llvm/0002`).
33. **Runtime, function table:** every program got a 4096-entry table; Qt needs more than 20,000. It's sized
    from the program's `dylink.0` section now.
34. **libc++abi:** its configure checks only compile, so it believed musl has `__cxa_thread_atexit_impl`
    and called it; it uses its own fallback now. **wayland:** the static libraries carry libffi, for builds
    that don't ask pkg-config (Qt).
35. **Qt QML on Linux without an MMU:** the JavaScript engine reserves memory and commits it with
    `mprotect()`, which NOMMU Linux doesn't have (`ENOSYS`); KWin crashed creating its scripting engine.
    `ENOSYS` means there's nothing to commit there (`recipes/qtdeclarative/0001`).
36. **libepoxy without `dlopen()`:** it aborted with "Couldn't open libEGL.so.1". It finds EGL functions
    through `wl_gl_symbol(name)` from the linked EGL library now (`recipes/libepoxy/0001`).
37. **zlib vs Qt's bundled zlib:** with zlib's headers in `/usr/include`, Qt modules compiled against them
    instead of Qt's `z_`-prefixed copy and called `inflate()`, which nothing defined. zlib's headers live in
    `/usr/include/zlib` now.
38. **KDE install paths:** ECM asked `qtpaths` where Qt's plugins and metatypes go, which answers for the
    build machine's Qt, so KDE libraries installed files under `out/host`. The paths are given now.
39. **D-Bus:** `dbus-daemon` failed with "Memory allocation failure" because uid 0 had no `/etc/passwd`
    entry; the system has `/etc/passwd` and `/etc/group` now.
40. **`pkg-build all` and cached libraries:** a library restored from CI's cache was skipped even when its
    package (libinput's data, dbus) wasn't in the repository, so `pkg install tinywl` failed in CI. Such
    libraries are rebuilt when their package is missing.
41. **Mesa, static:** Mesa builds its EGL, GBM, GLES and gallium libraries as shared libraries and loads its
    GBM backend with `dlopen()`. Here they're static archives merged into one, with the GBM DRI backend
    built in (`recipes/mesa/0001`).
42. **Mesa vs libwayland-cursor:** both export `os_create_anonymous_file()`, which only works when each is
    its own shared library. Linked into one program (KWin) it was a duplicate symbol; Mesa's is renamed.
43. **KWin's Vulkan context:** `vk::raii::Context` `dlopen()`s libvulkan.so.1 and called whatever `dlsym()`
    returned (a crash: "function signature mismatch"). KWin is built with the Vulkan library linked in
    (`recipes/kwin/0004`), and the Vulkan stub's `vkGetInstanceProcAddr` hands out its failing functions.
44. **softpipe's texture caches:** every OpenGL context allocated a texture cache for each of the 128 sampler
    slots of all 6 shader stages, about 192 MB, zero-filled. With an MMU it's never touched; here it's real
    memory, and KWin's context failed with `EGL_BAD_ALLOC`. They're allocated when a slot is first used now
    (`recipes/mesa/0002`).
45. **Resources in static libraries:** KWin's OpenGL shaders are Qt resources in libkwin, and a static
    library's resource initializer is only linked in when something refers to it ("Failed to read base
    shader"). `main()` calls `Q_INIT_RESOURCE` (`recipes/kwin/0001`).
46. **Static KDE packages, private dependencies:** a static library's private dependencies end up in its
    exported link interface, but its CMake package only finds the public ones ("The link interface of
    target KF6::NewStuffWidgets contains: Qt6::QuickWidgets but the target was not found").
    `pkgtools/cmake-static-deps.py` adds the missing `find_dependency()` calls after every install into
    the staging sysroot.
47. **Uninstalled internal static libraries:** upstream never installs helper libraries like KNewStuff's
    `knewstuff_qml_STATIC` or Konsole's `keyboardtranslator`, which static users of the installed ones
    (plasmashell with KNewStuff's QML plugin, Dolphin with Konsole's KPart) need. `wl_cmake_install`
    copies every static library a build made and did not install.
48. **`MODULE` at the end of the line:** `wl_kde_build` turns `SHARED`/`MODULE` libraries into static
    ones, but missed `add_library(konsolepart MODULE` with the sources on the next lines; wasm-ld then
    tried to make a shared library.
49. **Duplicate helpers:** KF6I18n and KF6WidgetsAddons both define `removeAcceleratorMarker()`; a program
    using both (Dolphin) failed with "duplicate symbol". KWidgetsAddons' copy is renamed.
50. **QProcess without fork():** with no MMU `fork()` fails, and musl's `vfork()` can't return twice on
    Wasm. Qt avoids `vfork()` on musl and always `fork()`s when a child process modifier is set (KPty for
    Konsole's shell, KProcessRunner for launching apps), so no Qt program could start another one. Qt now
    starts children with `clone(CLONE_VM|CLONE_VFORK)` and no stack of its own (the child runs below the
    suspended parent's stack pointer, like vfork() and BusyBox hush): forkfd's pidfd path, a clone-based
    fallback without pidfds, and `startDetached()`'s intermediate child (`recipes/qtbase/recipe`).
51. **SA_SIGINFO signal handlers** (musl, `patches/musl/0006`): `__libc_handle_signal` read the siginfo
    pointer from absolute address 8 instead of the signal frame, so every `SA_SIGINFO` handler was called
    as `handler(sig)` and trapped ("function signature mismatch"). Qt's SIGCHLD handler (forkfd) is one.
52. **exec() from C++ code** (`web/linux-worker.js`): a successful `exec()` collapsed the old program's
    stack by throwing a JS exception, which Wasm exception handling catches: in a `noexcept` C++ function
    (Qt's child between `clone()` and `execve()`) that meant `std::terminate()` ("libc++abi:
    terminating"). The worker now traps (`unreachable`), which Wasm code can't catch, and turns it back
    into its exec/panic signal where it catches it. Needs the updated site.
53. **KWin froze when a page flip was slow** (`recipes/kwin`): without logind, KWin's `NoopSession` opened
    the DRM and input devices blocking (logind hands out `O_NONBLOCK` fds). When a page flip took over a
    second, KWin's commit thread had the main thread read DRM events; if the main thread had already
    consumed the flip, that `read()` blocked forever and KWin stopped serving clients: plasmashell hung
    at startup with a black screen, more often on a busy machine. Found with `STACKS` (KWin's main thread
    in `drm_read` under `DrmCommitThread::handlePing`) and `fdstat` (`pkg install systest`). The devices
    are opened non-blocking now.
54. **A separate memory per process** (`kernel/patches/0009`, `web/linux*.js`, `docs/MMU.md`): Wasm has no
    MMU, so on nommu Linux every process lives in the kernel's memory and sees all the others. With
    `kernel.wasm_isolate=1` exec gives a program its own `WebAssembly.Memory`: user pointers become offsets
    into it, `copy_{from,to}_user`, `clear_user` and the futex atomics go through the host, an isolated
    process's mmaps take a gap in its own memory, the program file stays in kernel memory (each new thread
    compiles from it), threads and vfork children get their process's memory, `/proc/PID/cmdline` of another
    process is read through the page. The kernel's own nofault reads had to stop using `__get_user()` (it
    read the process's memory: `getcwd` and `readlink` returned garbage). Chrome allows about 124 such
    memories per tab; past that a program falls back to the kernel's memory.
55. **Shared memory between isolated processes, MMU on by default** (`kernel/patches/0010`, `docs/MMU.md`):
    a writable `MAP_SHARED` mapping of a memfd, shm or DRM dumb buffer is, in an isolated process, a copy in
    its own memory; the object stays in kernel memory with a shadow of the last merge. A small
    multi-memory Wasm module (`docs/sync.wat`) merges the three copies word by word (the process's change
    goes to the object, somebody else's change comes to the process) at the system calls that can hand data
    on or take it in: writes and reads on sockets, pipes and mapped files, poll and epoll, process-shared
    futexes, `msync`, `munmap`, DRM ioctls, `exit` and `wait`. Wayland, KWin, Plasma and Konsole run
    isolated; `kernel.wasm_isolate` defaults to 1. Merging costs about 0.25 ms per MB of mapped buffer. The
    KWin test now clicks below KWin's Breeze title bar (it clicked at the top edge of the window before).

## C++ (`wasm-c++`)

`recipes/libcxx` builds LLVM 18's libc++, libc++abi and libunwind for the target, static, with WebAssembly
exceptions (`-fwasm-exceptions`; the `__cpp_exception` tag is in `libwlrt`). `$CXX` in recipes is
`wasm-c++`, and CMake (`wl_cmake`) and meson (`wl_meson`) builds get it too. `pkg install cxxtest` checks
static constructors, containers, exceptions (through frames, rethrow, `exception_ptr`, from the library),
RTTI, `std::thread`/mutex/condition variables, an exception inside a thread, `std::filesystem` and chrono.

## setjmp/longjmp and main(void)

musl on this port had a no-op setjmp and an aborting longjmp. `pkgtools/rt` adds the runtime for LLVM's Wasm
exception-handling setjmp lowering (both the LLVM 18 and LLVM 19+ contracts) and a shim so `int main(void)`
programs start. `wasm-cc` and the on-device `cc` compile with `-mexception-handling -mllvm -wasm-enable-sjlj`.

## Mode 2 notes

`/init` registers x86-64 ELF files with binfmt_misc, so running any x86-64 program calls
`/usr/libexec/pkg/x86_64-runner`. The runner uses `qemu-x86_64` if a package ever provides it, otherwise Blink
(`pkg install blink`, installed automatically as a dependency of x86-64 packages).

A faster path later: QEMU user mode (linux-user) with the Wasm TCG backend that JIT-compiles x86 code to Wasm.
That needs linux-user ported to a Wasm host and a way for a process to compile generated Wasm at runtime (the
`__wl_host_call` bridge is a start).

## On-device compiling

`pkg install cc` gives `cc`/`gcc`/`clang` (C only for now). Each compile streams the sources to clang/lld
running in a worker of the page and writes the results back. Whole recipes (`pkg build`) are still built on
the build machine with `pkg-build`.

## Screen and input

```
program --ioctl--> /dev/dri/card0 (wasmdrm) --commit--> wasm_driver_display_update(addr, w, h, pitch, format)
                                                          -> display-worker.js paints Wasm memory on the canvas
canvas events --> shared ring buffer --> wasm_driver_input_get --> wasm_input --> /dev/input/event0 (keyboard)
                                                                                  /dev/input/event1 (pointer)
```

- `kernel/patches/0003`: `drivers/gpu/drm/tiny/wasmdrm.c` (GEM DMA buffers, simple display pipe, 1280x720
  preferred, up to 1920x1080, XRGB8888/ARGB8888, page flips complete at once) and
  `drivers/input/misc/wasm_input.c` (keyboard + absolute pointer, like QEMU's USB tablet).
- Scanout buffers live in the kernel's shared memory, so the display worker reads them directly: no copies
  through messages, and painting never blocks the page's main thread.
- Input events go through a ring buffer in shared memory that the kernel reads by itself, about 20-80 ms from
  click to screen on a 2-core machine.
- `pkg install drmdemo`: `drmdemo` takes over the screen with plain KMS ioctls (a square follows the pointer,
  Esc quits), `evdump` prints input events.

## Desktop plumbing (`systest`)

`pkg install systest`, then `systest` runs 37 checks, each in its own process with a time limit
(`systest -l` lists them, `systest NAME` runs one and prints `ok`). Current result: 35 pass, 2 known gaps:

- memfd sealing (`F_ADD_SEALS`): needs shmem, which needs an MMU. Wayland and Mesa ignore it.
- `dlopen`: no dynamic loader yet (every thread is a worker with its own function table, so loading code
  into a running process needs its own milestone). Qt is linked statically, plugins included.

The package also has `fdstat PID...`: for each open file of a running program (taken with `pidfd_getfd`,
nothing is consumed) the bytes queued to read and, for sockets, sent but not yet read by the peer, plus
what a zero-timeout `poll()` reports. With `STACKS` (`test/plasma-probe.mjs`) it tells a lost wakeup
(data queued, the program asleep in `poll()`) from a program blocked somewhere else.

Notes: a process sees 1 CPU in `sysconf(_SC_NPROCESSORS_ONLN)` because it is pinned to its own CPU (threads
still run in parallel, each on its own CPU while there are free ones). A thread on a CPU that isn't up yet
takes about 300 ms to start the first time; later ones take a few ms. Growing a shared memory file while it
is mapped still can't keep the old mapping's address.

## Wayland (`startwl`)

```
wl-demo --wayland (Unix socket, memfd buffers)--> tinywl (wlroots)
                                                    |-- libinput <- libudev-zero <- /dev/input/event*
                                                    |-- pixman renderer
                                                    '-- DRM backend: dumb buffers, atomic commits -> /dev/dri/card0
```

- Packages: `tinywl` (wlroots 0.20's small compositor; `startwl` sets `LIBSEAT_BACKEND=noop` so wlroots opens
  the devices itself, `WLR_RENDERER=pixman`, software cursor; log in `/tmp/tinywl.log`), `wl-demo` (a client:
  xdg-shell window in shared memory, animates, a dot follows the pointer and turns red on click, keys change
  its colour, Esc closes it), `xkb-data` and `libinput` (runtime data).
- Libraries in `recipes/`: libffi (small), wayland 1.26.0, wayland-protocols 1.50, libdrm 2.4.134, pixman
  0.46.4, libevdev 1.13.7, mtdev 1.1.7, libudev-zero 1.0.5, xkbcommon 1.13.2, libinput 1.32.0, libseat 0.9.3,
  libdisplay-info 0.4.0, wlroots 0.20.2 (pixman renderer, DRM + libinput backends, no Xwayland).
- In tinywl: Alt+Esc quits, Alt+F1 switches windows, Alt+drag moves a window.
- `test/wayland-test.mjs`: the compositor is on screen in under a second; pointer motion, clicks and keys
  reach the window.

## Qt 6 (`startwl qt-demo`)

```
qt-demo (QtWidgets, raster painting) --Qt Wayland plugin, wl_shm buffers--> tinywl --> /dev/dri/card0
```

- Qt 6.12.1, static: `recipes/qt6-host` builds Qt's tools for the build machine (moc, rcc, uic,
  qtwaylandscanner, into `out/host/qt6`), `recipes/qtbase` builds Core, Gui, Widgets, Network, Xml and
  Concurrent for Wasm Linux. Platform plugins are linked into the program: wayland (default, with xdg-shell
  and the title-bar decorations) and linuxfb (`QT_QPA_PLATFORM=linuxfb`, straight to `/dev/fb0`). No OpenGL,
  D-Bus, ICU or fontconfig yet; freetype, harfbuzz, libpng, libjpeg, zlib and pcre2 are Qt's bundled copies.
  In Qt 6.12 the Wayland client is part of qtbase.
- Fonts: `fonts-dejavu` (Sans, Sans Mono, Serif) in `/usr/lib/fonts`, where Qt looks without fontconfig.
- Apps: CMake with `find_package(Qt6 ...)` and `wl_cmake -DQT_HOST_PATH="$WL_HOST/qt6"` (see
  `recipes/qt-demo`), plus `qt_import_plugins()` for the platform plugins. A Qt Widgets program is about 31 MB
  of Wasm (10 MB as a package); the function-name section is stripped (`WL_KEEP_NAMES=1` keeps it).
- `pkg install qtcoretest`: Qt Core across threads (QMutex under contention, QWaitCondition, posted events
  from two threads, queued calls into a QThread). `test/qt-test.mjs`: Qt starts on its Wayland plugin, finds
  the fonts, the window is on screen about 5 s after `startwl`, the drawing shows up in the screen's pixels,
  a click fires the button's `clicked()`, typing goes into the text field.
- Debugging: `__wl_host_call(0x57ac, 0, 0, 0, 0)` from a program logs where its thread is (the Wasm stack) in
  the page's runtime log, and a Wasm crash logs its stack too.
- Qt has D-Bus now (`recipes/dbus`, for KDE), and Qt QML/Quick (`recipes/qtdeclarative`, software
  renderer, no JIT) for KWin.

## Mesa (`gltest`)

```
program --EGL (GBM / Wayland / surfaceless)--> Mesa 26.3 softpipe (OpenGL ES 3.1, on the CPU)
```

- `recipes/mesa`: Mesa's gallium softpipe driver renders OpenGL ES 2/3.1 (and desktop OpenGL) on the CPU.
  Not llvmpipe: that one generates machine code at runtime, and Wasm can't. EGL works on GBM (a compositor
  on the DRM device), Wayland (apps) and surfaceless; no GLX, Vulkan, shader cache or driconf.
- Static: everything is one archive, installed as `libEGL.a`, `libgbm.a` and `libGLESv2.a`, so a program
  links whichever it names and gets the rest. Mesa's shader compiler is C++: link with `$CXX`.
- Patch 0001: the GBM DRI backend is built in (no `dlopen()`), and `wl_gl_symbol(name)` gives libepoxy
  Mesa's EGL and GL functions by name (libepoxy's patch calls it instead of `dlsym()`).
- `pkg install gltest; gltest`: EGL on GBM, a GLES 2 context, draws a triangle into a 256x256 framebuffer,
  checks the pixels and times full-screen draws (about 17 Mpixel/s for a flat triangle).
- `recipes/gfx-stubs` is Vulkan only now: the headers and a library whose functions report that there is
  no Vulkan device (KWin is built against Vulkan).

## KWin (`startkwin qt-demo`)

```
qt-demo --Wayland--> KWin 6.8 (OpenGL ES compositing: Mesa softpipe, libinput) --> /dev/dri/card0
                     +-- D-Bus session bus (dbus-daemon), Qt QML, KDE Frameworks 6.32
```

- `pkg install kwin qt-demo`, open the Screen tab, then `startkwin qt-demo`. KWin (KDE Plasma's compositor,
  without the Plasma shell) takes over the screen and qt-demo opens in it. `startkwin` starts a D-Bus
  session bus, KWin on the DRM device and then the program; logs in `/tmp/kwin.log`.
- **KWin 6.8.4** composites with OpenGL ES through EGL on GBM, rendered on the CPU by Mesa's softpipe
  (`recipes/mesa`). KWin 6.8 has no QPainter compositing any more; 6.7.6 was the last one (its recipe and
  patches are in the git history). KWin's own Qt Quick content (OSDs, the window switcher) is drawn in
  software, because Qt itself is built without OpenGL.
- KWin is one static program (`kwin_wayland`, 61 MB of Wasm with Mesa, 15 MB as a package) with Qt QML/Quick, Qt SVG
  and these KDE Frameworks: KArchive, KConfig, KCoreAddons, KCrash, KDBusAddons, KGlobalAccel, KGuiAddons,
  KI18n, KIdleTime, KPackage, KService, KWidgetsAddons, KWindowSystem, KColorScheme, plus KDecoration.
  Not built: the configuration modules (they need Kirigami/KSvg), the effect plugins, X11/Xwayland, the
  screen locker, night light (KNightTime), the system bell (Canberra) and KWin's helper programs.
- KWin finds Mesa's EGL and OpenGL functions through libepoxy, which looks them up by name
  (`wl_gl_symbol`, no `dlopen`). There is no Vulkan: `recipes/gfx-stubs` has the Vulkan headers and a library
  whose functions report that there is no Vulkan device; `startkwin` sets `KWIN_DISABLE_VULKAN=1`.
- KWin patches (`recipes/kwin`): build it static and without what isn't built here (0001), against a Qt
  without Qt's OpenGL (0002, software Qt Quick path), without X11 headers (0003), and with the Vulkan library
  linked in instead of loaded with `dlopen()` (0004). Some core headers still include `<xcb/xcb.h>`, so
  libxcb's headers are built too.
- `test/kwin-test.mjs`: `gltest` (Mesa), then KWin on screen and qt-demo's window about 14 s after
  `startkwin`, its drawing in the screen's pixels, and a click and typing going through KWin's input
  handling into Qt. `test/kwin-probe.mjs` starts KWin with any program and prints the logs, processes,
  memory and the runtime log (Wasm crash stacks; repackage with `WL_KEEP_NAMES=1` for function names);
  `VM_ENV="NAME=value ..."` sets KWin's environment (Mesa's debug output:
  `EGL_LOG_LEVEL=debug MESA_LOG_LEVEL=debug`).

- **Plasma** (`pkg install plasma`, Screen tab, `startplasma`): plasmashell 6.8.4 in KWin, as one static
  program with every plugin and QML module it loads linked in (`recipes/plasma/static-link.sh`). The
  desktop (Breeze's "Next" image wallpaper, `~/Desktop` icons through KIO), the default panel (Kickoff,
  pager, task manager, system tray, digital clock, show desktop) and the desktop's right-click menu, in the
  Breeze look: the Breeze widget style in plasmashell and KWin's Breeze window decoration (title bars of
  Wayland apps, e.g. `qt-demo`). Not built yet: System Settings and the KCMs, notifications,
  audio/network applets. KRunner's applications/locations/shell runners are linked in (6.8.4.39);
  that Kickoff's search finds applications is not verified yet. Log: `/tmp/plasmashell.log`.
  plasmashell used to hang at startup now and then (black screen, log ending after "plasmashell icon
  theme"): KWin's main thread was stuck reading the DRM device (fix 53).
- **KDE apps** (`pkg install konsole dolphin`): Konsole and Dolphin 26.12, each one static program with
  the frameworks it uses and its runtime plugins (`pkgtools/kde-app-plugins.sh`: the KIO file worker,
  KWindowSystem's Wayland plugin, the icon engine, the Breeze style, plus per app: URL filters, Konsole's
  KPart for Dolphin's terminal panel, Dolphin's context menu actions). Their `.desktop` files put them
  in Kickoff. Without: ICU (Konsole's right-to-left text), Qt Multimedia, Baloo, fts (Dolphin's
  recursive folder sizes), the KIO workers that run as separate programs upstream (trash, sftp, ...).
  Qt and KDE programs start other programs (Konsole's shell, apps from Kickoff and Dolphin) without
  `fork()`: see fixes 50-52 below; `pkg install qprocesstest` checks it (`qprocesstest`, `clonetest a`..`k`).
- `test/plasma-probe.mjs`: boots, installs plasma, `startplasma`, then screenshots (`SHOTS=120,200`) and the
  logs; `PREP="..."` runs commands before, `VM_ENV="QT_LOGGING_RULES='kf.kio.*=true'"` sets the session's
  environment, `MID="..." MID_AT=240` runs a command during the session (a window, or with `MID_FG=1` a log
  dump), `CLICKS="right:700,400;left:33,875"` clicks and screenshots each. Plasma needs two to four
  minutes to settle on a 2-core machine. `STACKS='^(sh|plasmashell) '` pauses the matching Web Workers
  (one per task, named after it) over the DevTools protocol and prints their call stacks: where a hung
  program waits, down to the syscall in the kernel (function names from the binary's exports, wasm
  offsets for the rest; `_build/bin/<program>` keeps the name section to look them up).

## Road to KDE Plasma

1. Display + input: DRM/KMS, evdev, canvas (done)
2. Threads, shared memory, sockets and the other syscalls Qt and Wayland need (done)
3. A software-rendered Wayland compositor and a first Wayland app (done)
4. Qt 6 (software rendering) and C++ (done; static linking)
5. KDE Frameworks, Mesa (software OpenGL ES), KWin 6.8 with OpenGL compositing (done) and the Plasma
   shell (done: desktop, default panel, Breeze; next: Kickoff search (runners), System Settings, notifications)
6. KDE apps: Konsole, Dolphin (next: System Settings, more apps, LibreOffice)
7. Shared libraries/dlopen (starting programs from Qt/KDE without fork: done)

Stop point set by the project owner (2026-12-14): KDE with Discover working, Firefox, LibreOffice, most apps,
Steam (at least its game menu) and Minecraft. Order, with what each needs:

7b. JIT base, `dlopen` and threads (done): `wl_module_load`/`dlopen` load generated or PIC Wasm modules into a
    running program, every thread gets the same function table (docs/JIT.md; tests `jittest`, `dltest`).
    Blink has a path JIT with inline translation of ALU, mov, lea, inc/dec, jumps, memory operands and
    push/pop/call/ret (patches/blink/0004, 4.5x on integer code, `x86bench`; checked by `x86jit`); next: shifts,
    imul, registers in Wasm locals, chaining paths.
8. (done: `fork()` without exec via Asyncify, build with `WL_FORK=1`, test `forktest`.) Also done: `/proc/PID/mem`,
   `process_vm_readv/writev` (test `memtest`). Left: switch Firefox's and Steam's builds to `WL_FORK=1` when they get ported.
9. Shared libraries: `dlopen` and a dynamic linker for Wasm (plugins, Java's native libraries, Firefox).
10. KDE: System Settings, notifications, session services (kglobalaccel, kded), Discover with a backend for
    `pkg`, more KDE apps.
    Discover (work in progress, 2026-12-15): `recipes/discover` (6.8.4 without AppStream/PackageKit/Purpose, its own
    `pkg` backend in `recipes/discover/pkgbackend`), `recipes/kirigami-addons`, `pkgtools/kde-app-qml.sh`
    (static QML modules for apps). Not built or run yet: CI only, listed in `WL_ALLOW_FAIL` so a failure does not
    block the other packages.
11. LibreOffice (huge C++ build; UNO components load libraries: needs 9).
12. Firefox (Rust and C++, hours of CI; no JIT on Wasm, so SpiderMonkey runs as an interpreter; needs 8, 9).
13. Java and Minecraft (a JVM without JIT, LWJGL's native libraries, OpenGL through Mesa's software renderer:
    expect it to be slow; needs 9).
14. Steam: x86 only, so through the Blink emulator (no JIT: slow); its client is Chromium-based. Realistic
    goal: the client's window and menu, games are out of reach.

## CI (GitHub Actions)

`.github/workflows/build.yml` builds everything from scratch on a GitHub runner (toolchain, kernel, packages,
website) and runs the five headless Chrome tests (boot, display, Wayland, Qt, KWin). The LLVM toolchain and
the built libraries (`out/deps`, `out/host`, Qt included) are cached between runs, also after a failed run.
Each run publishes `web.tar.gz` (the website), `deps.tar.gz` (libraries and build-machine tools, to continue
building elsewhere) and the test logs to the `ci-latest` release.

## Hosting

Upload `out/web` to Cloudflare Pages. `_headers` sends the cross-origin isolation
headers SharedArrayBuffer needs, and `coi-serviceworker.min.js` covers hosts that
can't send headers.

## Licenses

The kernel, BusyBox and the runtime are GPL-2.0, musl is MIT. The scripts in this
repo are GPL-2.0 to match. The Wayland stack is MIT-style (wayland, wayland-protocols, wlroots, libinput,
libevdev, mtdev, libdrm, pixman, xkbcommon, xkeyboard-config, seatd, libdisplay-info); libudev-zero is ISC.
Qt 6 is LGPL-3.0 (statically linked here: the recipes and patches in this repo are what's needed to relink
it); LLVM's libc++/libc++abi/libunwind are Apache-2.0 with LLVM exception; the DejaVu fonts have their own
free license (`/usr/share/licenses/fonts-dejavu`).
