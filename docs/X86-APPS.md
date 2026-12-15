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

## Firefox (recipes/firefox): status 2026-12-15 (evening)

`pkg install firefox` (~150 MiB) and `firefox-esr --version` ("Mozilla Firefox 153.5.1esr") work. Fixed today:

1. futex/threads: Blink is built with threads, fork and sockets (recipes/blink 1.7.0-git, `WL_FORK=1`). The path JIT
   keeps a table per thread (a compiled function lives in the function table of the Wasm instance that made it;
   a shared table segfaulted) and a spin lock around recording/compiling. Tested with a pthread + fork x86 program.
2. "Couldn't load XPCOM": `/proc/self/exe` was `/usr/bin/blink`; `readlink` now returns the emulated program.
3. libselinux1 added to debs.lock (libmozgtk needs it).
4. The earlier "Illegal instruction" did not come back.

More fixes found with a debug Blink (`MODE=dbg`, then `blink -s -L /tmp/b.log prog`; the release build logs nothing):
SOCK_SEQPACKET sockets, SO_PASSCRED/SO_PEERCRED/SO_LINGER options (Firefox's IPC), and the JIT table after `fork()`
(a child's Wasm function table has none of the parent's compiled paths: "null function" crash, now flushed).
The "Killed"/segfault seen before was Firefox aborting on the failed socketpair/setsockopt, then Blink's exit path
killing its other threads.

Open: `firefox-esr --headless --screenshot x.png about:blank` now runs past that point but takes more than 9 minutes
without finishing under Blink in the local test (no crash, no screenshot yet). Needs a longer run, and probably a
faster path (the JIT covers only straight-line integer code: SSE/AVX and calls through the PLT still interpret).
