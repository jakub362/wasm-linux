# Regenerate the patch from the working tree: everything but what port-crates.py does by itself
cd /home/claude/ff/firefox-153.9.0
P=/home/claude/wasm-linux/patches/firefox/0001-wasm-linux.patch
git add -N dom/media/platforms/ffmpeg/ffvpx/StaticSymbols.c xpcom/reflect/xptcall third_party/rust/libc/src/unix/linux_like/linux/musl/b32/wasm32 2>/dev/null
{ sed '/^diff --git/,$d' $P; git diff -- . ':!third_party/rust' ':!servo/components/style/global_style_data.rs'; git diff -- third_party/rust/libc third_party/rust/cc ':!*.cargo-checksum.json'; } > /tmp/new.patch && mv /tmp/new.patch $P
grep "^+++" $P | wc -l
