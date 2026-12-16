# Rust for Wasm Linux (Stage 1 of docs/FIREFOX-NATIVE.md)

Target `wasm32-wasm-linux-musl` (`rust/wasm32-wasm-linux-musl.json`): std is built with `-Zbuild-std` and linked with
`pkgtools/wasm-cc` (our clang wrapper + musl sysroot + libwlrt), so Rust code ends up as an ordinary Wasm Linux program.

    pkgtools/wasm-cargo build --release      # run in a crate directory; first call prepares out/rust

`pkgtools/rust-wasm-setup.sh` makes a private patched copy of the toolchain's rust-src in `out/rust/src`
(patches in `rust/patches/`):

- `0001` std: use the unix argument code on this target (the built-in wasm32-wali spec uses WALI args)
- `0002` core: `c_long` is 32-bit here (musl wasm32 ILP32; WALI uses 64-bit)
- `libc-0.2.185-wasm-linux.patch`: wasm32 branch of the musl b32 module (generic syscall numbers, `struct stat` of 152 bytes)
  and no early `-lc` (wasm-cc appends libc after libwlrt, otherwise libc.a's `fork` wins over ours)

Checked: `stat`, `timespec`, `sockaddr_storage`, `dirent`, `termios`, `pthread_mutex_t` sizes are identical in C and Rust
(152/16/128/280/60/24). `rust/test-hello` runs in the guest: spawns a thread (sum=55), prints, argv via `__main_argc_argv`.

Known gaps: `std::env::args()` is empty when the entry is `__main_argc_argv` with `#![no_main]` (std's args init is skipped; real
`fn main` crates need `main` to receive argc/argv from crt1, to be fixed in libwlrt's main_void); `SYS_futex` still maps to the
time64 number; panic=abort only (unwind symbols are stubbed in `rust/wl-rust-stubs.c`); needs rustup stable with `rust-src`.
