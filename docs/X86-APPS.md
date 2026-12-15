# Big programs as x86-64 binaries (mode=qemu)

Firefox, LibreOffice, Steam and Minecraft cannot be compiled for Wasm Linux in any reasonable time (Rust for a target
that does not exist, GTK3 and dozens of libraries, hours-long native build steps). Their official x86-64 Linux builds
run instead in the Blink emulator, with a path JIT (docs/JIT.md).

- `pkgtools/deb-closure.py INDEX package...` lists the Debian packages (glibc, GTK3, ...) a program needs;
  `recipes/<name>/debs.lock` is its output (name, version, pool file, sha256, size), and the recipe downloads and
  unpacks exactly those. Regenerate the lock for another Debian release.
- A recipe with `bundle=no` is built into the repo (release asset) but not offered on the website (too big for it).
- Dynamic glibc programs work under Blink (checked 2026-12-15 with Debian's `echo`: `/lib64/ld-linux-x86-64.so.2`
  from the package, libraries in `/usr/lib/x86_64-linux-gnu`).

## Firefox (recipes/firefox): status 2026-12-15

Installs (`pkg install firefox`, ~150 MiB) and starts, then stops at once:

1. "The futex facility returned an unexpected error code": glibc threads need futex(2), which Blink only has when it
   is built with threads (`--disable-threads` in recipes/blink today). Next: build Blink with threads, fork and
   sockets on Wasm Linux (host pthreads and clone are there now), and test with a small multithreaded x86 program.
2. "Illegal instruction": Firefox's startup code probably uses an instruction Blink does not emulate (AVX, BMI, ...);
   find which one (`blink -s`/the fault address) and either emulate it or set `GLIBC_TUNABLES=glibc.cpu.hwcaps=...`.
3. Display: Wayland (`MOZ_ENABLE_WAYLAND=1`) against KWin; GTK3 under emulation, not tried yet.
