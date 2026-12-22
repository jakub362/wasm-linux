#!/bin/sh
# Makes out/rust/bin/rustc: the stable compiler with the Wasm Linux target installed like any other, std included
# (docs/RUST.md). For projects that drive cargo themselves (Firefox) and can't pass -Zbuild-std:
#   RUSTC=out/rust/bin/rustc cargo build --target wasm32-wasm-linux-musl
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/rust-wasm-env.sh"
"$here/rust-wasm-setup.sh"
R="$WL_OUT/rust"
T=wasm32-wasm-linux-musl
[ -f "$R/sysroot/.ready" ] && exit 0

rm -rf "$R/sysroot" "$R/bin"
# the real sysroot, by links, plus our target
real=$(rustc --print sysroot)
s="$R/sysroot"
mkdir -p "$s/lib/rustlib/$T/lib"
for f in "$real"/*; do [ "${f##*/}" = lib ] || ln -s "$f" "$s/"; done
for f in "$real"/lib/*; do [ "${f##*/}" = rustlib ] || ln -s "$f" "$s/lib/"; done
for f in "$real"/lib/rustlib/*; do ln -s "$f" "$s/lib/rustlib/"; done
cp "$WL_HOME/rust/$T.json" "$s/lib/rustlib/$T/target.json"

mkdir -p "$R/bin"
cat > "$R/bin/rustc" <<EOT
#!/bin/sh
# made by pkgtools/rust-wasm-sysroot.sh; a target given by a JSON file needs -Zunstable-options
RUSTC_BOOTSTRAP=1 exec "$real/bin/rustc" --sysroot "$s" -Zunstable-options "\$@"
EOT
chmod +x "$R/bin/rustc"

# build std once, through an empty crate. With the target given by name: rustc records in each library whether its
# target was a name or a JSON file, and refuses to mix them.
c="$R/stdcrate"
rm -rf "$c"; mkdir -p "$c/src"
printf '[package]\nname = "stdcrate"\nversion = "0.0.0"\nedition = "2021"\n[workspace]\n[profile.release]\npanic = "abort"\n' > "$c/Cargo.toml"
: > "$c/src/lib.rs"
# With LLVM bitcode inside, like the std rustup installs: a project that links with LTO reads it (Firefox does).
(cd "$c" && RUSTFLAGS="-Cembed-bitcode=yes" RUSTC="$R/bin/rustc" WL_RUST_TARGET=$T "$here/wasm-cargo" build --release)
cp "$c/target/$T/release/deps/"*.rlib "$s/lib/rustlib/$T/lib/"
rm -f "$s/lib/rustlib/$T/lib/libstdcrate"*

touch "$s/.ready"
echo "rust-wasm: $R/bin/rustc knows $T"
