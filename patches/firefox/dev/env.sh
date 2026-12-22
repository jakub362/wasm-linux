export LW_WORKSPACE=/home/claude/lw LW_ROOT=/home/claude/linux-wasm WL_HOME=/home/claude/wasm-linux
. /home/claude/wasm-linux/pkgtools/rust-wasm-env.sh
export REAL_LLVM=/usr/lib/llvm-19/bin
export PATH=/home/claude/cbindgen/bin:$PATH
export MOZCONFIG=/home/claude/ff/mozconfig-js MACH_BUILD_PYTHON_NATIVE_PACKAGE_SOURCE=none MOZBUILD_STATE_PATH=/home/claude/ff/state
mkdir -p $MOZBUILD_STATE_PATH
unset RUSTFLAGS RUSTC_BOOTSTRAP CC CXX CFLAGS CXXFLAGS LDFLAGS
export CXXSTDLIB=""
unset CXXSTDLIB
export CXXSTDLIB_wasm32_wasm_linux_musl=""
_S=/home/claude/lw/install/musl-wasm32_nommu; _D=/home/claude/wasm-linux/out/deps
export BINDGEN_EXTRA_CLANG_ARGS_wasm32_wasm_linux_musl="--target=wasm32-unknown-unknown --sysroot=$_S -D__linux__ -D__unix__ -D__unix -fvisibility=default -nostdinc++ -isystem $_D/usr/include/c++/v1 -isystem $_S/include -idirafter /home/claude/wasm-linux/pkgtools/rt -idirafter /home/claude/lw/install/kernel-wasm32_nommu/include -Xclang -target-feature -Xclang +atomics -Xclang -target-feature -Xclang +bulk-memory"
export WL_LINK_LIST=1
