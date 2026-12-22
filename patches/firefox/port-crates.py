#!/usr/bin/env python3
"""Adapts the Rust crates in Firefox's source to Wasm Linux (docs/FIREFOX-NATIVE.md). Run in the source directory.

Most crates take wasm32 to mean a page in a browser: no threads, no files, futures that aren't Send, JavaScript for the
clock. Here it is a Unix system. So where a crate asks for wasm32, ask for "wasm32, and not Linux". Crates that ask in
order to use the processor (SIMD, instructions) are left alone, and so are the ones 0001-wasm-linux.patch changes.
"""
import json
import os
import re

KEEP = {
    "bytemuck", "cc", "compiler_builtins", "encoding_rs", "hashbrown", "libc", "libm", "libz-rs-sys", "linux-raw-sys",
    "memchr", "object", "simd-adler32", "simdutf8", "wasi", "wasm-smith", "wast", "wit-bindgen-rt", "zerocopy", "zlib-rs",
}
COND = re.compile(r'\b(target_arch\s*=\s*(\\?")wasm32\\?"|target_family\s*=\s*(\\?")wasm\\?")')


def port(match):
    quote = match.group(2) or match.group(3)
    return f"all({match.group(1)}, not(target_os = {quote}linux{quote}))"


def rewrite(path, function):
    with open(path, encoding="utf-8") as f:
        old = f.read()
    new = function(old)
    if new == old:
        return False
    with open(path, "w", encoding="utf-8") as f:
        f.write(new)
    return True


def sources(top):
    for folder, _, files in os.walk(top):
        for name in files:
            if name.endswith(".rs") or name == "Cargo.toml":
                yield os.path.join(folder, name)


if os.path.exists(".wasm-linux-crates"):
    raise SystemExit("done already")
changed = set()
vendored = "third_party/rust"
for crate in sorted(os.listdir(vendored)):
    if crate in KEEP or not os.path.isdir(f"{vendored}/{crate}"):
        continue
    for path in sources(f"{vendored}/{crate}"):
        if rewrite(path, lambda s: COND.sub(port, s)):
            changed.add(crate)
for path in ("servo/components/style/global_style_data.rs",):
    rewrite(path, lambda s: COND.sub(port, s))

# Kernel interface tables: 32-bit RISC-V has the generic ones, like ours.
if rewrite(f"{vendored}/linux-raw-sys/src/lib.rs", lambda s: s if "wasm32" in s else re.sub(
        r'target_arch = "riscv32"', 'any(target_arch = "riscv32", target_arch = "wasm32")', s)):
    changed.add("linux-raw-sys")

if rewrite(f"{vendored}/rustix/src/ioctl/linux.rs", lambda s: s.replace(
        '    target_arch = "riscv32",\n', '    target_arch = "riscv32",\n    target_arch = "wasm32",\n')):
    changed.add("rustix")
if rewrite(f"{vendored}/authenticator/src/transport/linux/hidwrapper.rs", lambda s: s.replace(
        '#[cfg(all(target_arch = "riscv64", target_endian = "little"))]',
        '#[cfg(any(all(target_arch = "riscv64", target_endian = "little"), target_arch = "wasm32"))]')):
    changed.add("authenticator")
# libclang knows the target by LLVM's name
if rewrite(f"{vendored}/bindgen/lib.rs", lambda s: s.replace(
        """    let mut triple: Vec<&str> = rust_target""",
        """    if rust_target == "wasm32-wasm-linux-musl" {
        return "wasm32-unknown-unknown".into();
    }

    let mut triple: Vec<&str> = rust_target""", 1)):
    changed.add("bindgen")

# cargo compares vendored files with checksums
for crate in changed | {"cc", "libc"}:
    path = f"{vendored}/{crate}/.cargo-checksum.json"
    with open(path) as f:
        sums = json.load(f)
    sums["files"] = {}
    with open(path, "w") as f:
        json.dump(sums, f)
print("ported crates:", " ".join(sorted(changed)))
open(".wasm-linux-crates", "w").close()
