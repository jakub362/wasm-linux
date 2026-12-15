# Firefox built natively for Wasm Linux (plan, nothing built yet)

Goal: a Firefox that is Wasm code (no emulator), so it runs at Wasm speed. The Debian x86-64 package run by Blink
(docs/X86-APPS.md) stays as the fallback. Each stage is its own recipe/CI step and gets committed when it works.

1. **Rust toolchain for the target.** Custom target JSON (wasm32, Linux, our musl) and `-Zbuild-std` (nightly) or a
   cross-built std. Test: a hello world with threads, plus a crate that uses `libc` (needs the target's libc bindings).
   Recipe `rust-wasm` (host tool, built once, published as a build tool package).
2. **Build dependencies as Wasm static libraries** (recipes, as Qt/KF6 already are): zlib, libpng, libjpeg-turbo,
   freetype, fontconfig, harfbuzz, cairo, pango, ICU, nspr, nss, sqlite, libevent, libvpx/dav1d (optional),
   gtk3 or a Wayland-only widget layer. GTK3 + its stack is the largest part; a headless/Wayland-only build
   (`--enable-default-toolkit=cairo-gtk3-wayland-only`) still needs GTK3.
3. **SpiderMonkey** (js/src) first, as a standalone shell: `--disable-jit` style build (no machine-code JIT on
   Wasm, interpreter + baseline interpreter only). Test: run the shell, run test262 subset. This is also a useful
   deliverable by itself (a JS engine for the guest).
4. **Gecko** with `mozconfig` for the target, `--disable-crashreporter --disable-sandbox --disable-webrtc
   --disable-updater --without-wasm-sandboxed-libraries`, link as one static Wasm (like Plasma's static-link.sh).
5. Package `firefox-native` (large; same hosting question as the x86 package).

Known blockers to check first: Rust target support in the crates Firefox pulls (webrender, neqo, style, wgpu),
build time (hours: a free GitHub runner has a 6 h limit and 14 GB disk, so Gecko may need splitting into cached
stages), and Wasm memory (a 32-bit address space: libxul alone is ~180 MiB of code in x86-64; as Wasm similar).
Stage 1 decides whether the rest is worth doing.
