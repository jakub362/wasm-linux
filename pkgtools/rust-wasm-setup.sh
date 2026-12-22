#!/bin/sh
# Prepares Rust for the Wasm Linux target (docs/RUST.md): a patched copy of rust-src (std/core/libc) in
# $WL_OUT/rust and the C stubs object. Needs rustup with a stable toolchain (RUSTC_BOOTSTRAP=1 enables -Zbuild-std).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
WL_HOME=$(dirname "$here")
export WL_HOME
: "${WL_OUT:=$WL_HOME/out}"
R="$WL_OUT/rust"
[ -f "$R/.ready" ] && exit 0
mkdir -p "$R"
. "$here/rust-wasm-env.sh"

rustup toolchain install "$RUSTUP_TOOLCHAIN" --profile minimal --component rust-src >/dev/null 2>&1 || true
sysroot=$(rustc --print sysroot)
srcroot="$sysroot/lib/rustlib/src/rust"
[ -d "$srcroot/library" ] || { echo "rust-src not installed" >&2; exit 1; }

# 1. a private copy of the standard library sources, patched
rm -rf "$R/src" && mkdir -p "$R/src"
cp -r "$srcroot/library" "$R/src/library"
[ -d "$srcroot/src" ] && cp -r "$srcroot/src" "$R/src/src" 2>/dev/null || true
for p in "$WL_HOME"/rust/patches/000*.patch; do patch -p1 -d "$R/src" <"$p" >/dev/null; done

# 2. the libc crate version std is locked to, patched for our musl (b32 layout, no -lc: wasm-cc adds it)
ver=$(awk '/^name = "libc"/{getline; gsub(/[^0-9.]/,"",$3); print $3; exit}' "$R/src/library/Cargo.lock")
tmp=$(mktemp -d); (cd "$tmp" && cargo init --name fetchlibc -q . && cargo add "libc@=$ver" -q && cargo fetch -q)
cratedir=$(ls -d "${CARGO_HOME:-$HOME/.cargo}"/registry/src/*/libc-"$ver")
rm -rf "$R/libc" "$tmp"; mkdir -p "$R/libc-tmp" && cp -r "$cratedir" "$R/libc-tmp/libc"
patch -p1 -d "$R/libc-tmp" <"$WL_HOME/rust/patches/libc-0.2.185-wasm-linux.patch" >/dev/null
mv "$R/libc-tmp/libc" "$R/libc" && rmdir "$R/libc-tmp"
python3 - "$R/src/library/Cargo.toml" "$R/libc" <<'EOT'
import sys
p, libc = sys.argv[1], sys.argv[2]
s = open(p).read()
assert s.count("[patch.crates-io]\n") == 1
s = s.replace("[patch.crates-io]\n", '[patch.crates-io]\nlibc = { path = "%s" }\n' % libc, 1)
open(p, "w").write(s)
EOT

# 3. C stubs (libunwind symbols std references; nothing runs with panic=abort)
sh -c '
	. "$0/pkgtools/rust-wasm-env.sh"
	wasm-cc -O2 -c "$0/rust/wl-rust-stubs.c" -o "$1/wl-rust-stubs.o"
' "$WL_HOME" "$R" >/dev/null
touch "$R/.ready"
echo "rust-wasm: ready in $R"
