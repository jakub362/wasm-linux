# Firefox built natively for Wasm Linux (stages 1 to 3 done, stage 4 next)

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
4. **Gecko** with `mozconfig` for the target, `--disable-crashreporter --disable-sandbox --disable-webrtc
   --disable-updater --without-wasm-sandboxed-libraries`, link as one static Wasm (like Plasma's static-link.sh).
5. Package `firefox-native` (large; same hosting question as the x86 package).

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
