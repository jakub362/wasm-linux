# Firefox built natively for Wasm Linux (stages 1 to 4 done, stage 5 next)

Goal: a Firefox that is Wasm code (no emulator), so it runs at Wasm speed. The Debian x86-64 package run by Blink
(docs/X86-APPS.md) stays as the fallback. Each stage is its own recipe/CI step and gets committed when it works.

1. **Rust toolchain for the target.** Custom target JSON (wasm32, Linux, our musl) and `-Zbuild-std` (nightly) or a
   cross-built std. Test: a hello world with threads, plus a crate that uses `libc` (needs the target's libc bindings).
   Recipe `rust-wasm` (host tool, built once, published as a build tool package).
2. **Build dependencies as Wasm static libraries.** Firefox carries its own copies of ICU, NSPR, NSS, SQLite, HarfBuzz,
   libpng, libjpeg-turbo, libwebp, libvpx, dav1d and libevent, so what it needs from outside is the GTK3 stack
   (docs/GTK.md), D-Bus and libffi. Done: everything up to GTK 3.24 on Wayland; `gtktest` opens a window in the guest
   and takes clicks and typing.
3. **SpiderMonkey** (done: `recipes/spidermonkey`, `patches/firefox/`). The js shell of Firefox 153 ESR runs in the guest
   with ICU, garbage collection and helper threads. See "SpiderMonkey" below.
4. **Gecko** (done: `recipes/firefox-native`, `patches/firefox/`). Firefox 153 ESR runs in the guest as one program: a
   window, pages, JavaScript, tabs, clicks and typing. See "The browser" below.
5. Package `firefox-native` (87 MB; same hosting question as the x86 package) from a build that CI can repeat. Until then
   the recipe packages an object directory from a development machine (`WL_FF_OBJ`).

Known blockers to check first: Rust target support in the crates Firefox pulls (webrender, neqo, style, wgpu),
build time (hours: a free GitHub runner has a 6 h limit and 14 GB disk, so Gecko may need splitting into cached
stages), and Wasm memory (a 32-bit address space: libxul alone is ~180 MiB of code in x86-64; as Wasm similar).
Stage 1 decides whether the rest is worth doing.

## SpiderMonkey

The target is `wasm32-unknown-linux-musl` for Mozilla's build system (Linux and Unix as far as the sources care) and
`wasm32-wasm-linux-musl` for Rust. Mozilla also builds the engine for WASI, so much of the Wasm work was there already.

- **Compilers.** Firefox 153 wants clang 19: `pkgtools/clang19-env.sh` combines the system's with our patched wasm-ld.
  Rust is an ordinary rustc with our target installed (`pkgtools/rust-wasm-sysroot.sh`), std built with bitcode for LTO.
- **No machine code JIT.** Code runs in the Portable Baseline Interpreter (inline caches, no generated code). WebAssembly
  in JavaScript is not available: the engine has no interpreter for it.
- **No MMU.** The GC asks for 1 MiB chunks aligned to 1 MiB with `mmap()`. Joining two neighbouring mappings works, but
  `munmap()` can't free them in one call, so chunks are always cut from a larger mapping. `mprotect()` does nothing.
- **Stack.** Endless recursion ends in the usual "too much recursion" error.

Speed, measured in the guest against V8 without its JIT (`node --jitless`) on the same machine, in ms, single runs of a
build with Mozilla's hardening flags:

| Test | js (Wasm Linux) | V8 jitless (native) |
| --- | --- | --- |
| loop, 5 million steps | 1001 | 93 |
| fib(27) | 249 | 28 |
| properties, 1 million | 450 | 50 |
| array sort, 100 000 | 81 | 61 |
| JSON, 20 000 objects | 165 | 25 |

The first seconds are the slowest: in a longer run the loop took 1004 ms at first and 460 ms from the tenth round on,
probably because the browser compiles the interpreter with its optimizing compiler only after a while. Ideas: ICs compiled ahead of time
(`--enable-aot-ics`), and JavaScript compiled to Wasm at run time through the JIT interface Blink uses here.

## The browser

One static program, 220 MB of Wasm (87 MB packaged with its resources), with GTK 3 and everything below it. One process
(`MOZ_FORCE_DISABLE_E10S=1`), software WebRender, the interpreter described above.

- **Shared libraries.** `mach build` runs with `WL_LINK_LIST=1`: each library or program it links becomes a list of its
  objects. `recipes/firefox-native/link.sh` links the program from those lists. What Firefox loads at run time is in it as well:
  NSS's softoken (`NSS_STATIC_SOFTOKEN`), ffvpx (a table of its functions), GTK functions (`dlsyms.c`).
- **Two copies of a library.** Firefox has its own cairo, pixman, harfbuzz, expat..., GTK needs the system's.
  `pkgtools/wasm-isolate.py` renames the 2500 symbols that both have, in the system's.
- **Function pointers.** XPCOM calls methods by number with 24 integers (`xptcall_wasm.h`), GLib casts callbacks:
  `pkgtools/wasm-fpcast.c`, written for this (docs/GTK.md).
- **Limits of V8**: 100000 data segments (merged at the link), 7.6 MB for a function (the one that relocates the data is
  split), and the kernel's 128 MB for a contiguous block (kernel patch 0015: programs go to the browser in pieces, and are
  compiled once per process instead of once per thread).
- **Shared memory.** The kernel can't map a file twice without an MMU, so all mappings of one object are the same buffer in
  the process. Window buffers are real shared memory, for the compositor.

Tested by hand in headless Chrome with `recipes/firefox-native/test.html`: layout, canvas, SVG, `crypto.subtle`, a worker, a
button, a text field, a new tab. On a two-core machine the page is there some 50 s after the start, most of it probably the
browser compiling the program. A loop of a million steps takes 170 to 180 ms.

Not done: sound (cubeb's OSS backend needs OSS 4), WebGL, WebRTC, WebAssembly in pages, js-ctypes callbacks, helper processes
(`fork()` fails). HTTP works over the guest's own TCP/IP (a page from 127.0.0.1); the guest has no way out to the
internet yet, which takes a network device and a relay (browsers can't open TCP connections). Without a network the log is full of failed requests to Mozilla's servers.

`patches/firefox/dev/` has the scripts of the development build, with that machine's paths.
