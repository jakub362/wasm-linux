# Rust for Wasm Linux (Stage 1 of docs/FIREFOX-NATIVE.md)

Target `wasm32-wasm-linux-musl` (`rust/wasm32-wasm-linux-musl.json`): std is built with `-Zbuild-std` and linked with
`pkgtools/wasm-cc` (our clang wrapper + musl sysroot + libwlrt), so Rust code ends up as an ordinary Wasm Linux program.

    pkgtools/wasm-cargo build --release      # run in a crate directory; first call prepares out/rust

`pkgtools/rust-wasm-setup.sh` makes a private patched copy of the toolchain's rust-src in `out/rust/src`
(patches in `rust/patches/`):

- `0001` std: use the unix argument code on this target (the built-in wasm32-wali spec uses WALI args)
- `0002` core: `c_long` is 32-bit here (musl wasm32 ILP32; WALI uses 64-bit)
- `0003` std: no guard page for the stack overflow handler (there is no `mprotect()` without an MMU)
- `libc-0.2.185-wasm-linux.patch`: wasm32 branch of the musl b32 module (generic syscall numbers, `struct stat` of 152 bytes);
  musl's 64-bit time functions (`__clock_gettime64`...; without them every time value is garbage); `syscall()` goes
  to `__wl_syscall` in libwlrt, because musl's own takes the argument count first; no early `-lc` (wasm-cc appends libc
  after libwlrt, otherwise libc.a's `fork` wins over ours)

An ordinary `fn main()` works, with arguments. The kernel has to have patch 0014: std calls `futex` with fewer
arguments than it takes, and that used to panic the kernel.

Checked in the guest by `rust/test-hello` (`rusthello a 'b c'`): arguments, a mutex contended by 4 threads, condition
variables with and without timeout, channels, HashMap, file metadata and times, directories, error codes, Unix sockets.
Structure sizes compared between C and Rust: `stat`, `timespec`, `sockaddr_storage`, `dirent`, `termios`, `pthread_mutex_t`.

`pkgtools/rust-wasm-sysroot.sh` makes `out/rust/bin/rustc`, a rustc that has this target installed with std, for projects that
run cargo themselves (Firefox does). The Rust version is pinned in `pkgtools/rust-wasm-env.sh`, because the patches fit it.

Known gaps: panic=abort only (unwind symbols are stubbed in `rust/wl-rust-stubs.c` and `pkgtools/rt/unwind.c`); `std::process` and TCP are not tested
yet; needs rustup.
