# Environment for linking Rust with the Wasm Linux C toolchain (sourced by rust-wasm-setup.sh and wasm-cargo).
_h=$(cd "$(dirname "${BASH_SOURCE:-$0}")" 2>/dev/null && pwd)
: "${WL_HOME:=$(dirname "$_h")}"
: "${LW_WORKSPACE:=$HOME/lw}" "${LW_ROOT:=$HOME/src/linux-wasm}" "${WL_OUT:=$WL_HOME/out}" "${LW_VARIANT:=wasm32_nommu}"
export LW_WORKSPACE LW_ROOT WL_OUT LW_VARIANT LW_ARCH=wasm32 WL_HOME
export LW_INSTALL="$LW_WORKSPACE/install"
export WL_SYSROOT="$LW_INSTALL/musl-$LW_VARIANT" WL_KERNEL_HEADERS="$LW_INSTALL/kernel-$LW_VARIANT/include"
export REAL_LLVM="$LW_INSTALL/llvm/bin" WL_DEPS="$WL_OUT/deps" WL_RT_LIB="$WL_OUT/rt/libwlrt.a"
export PATH="$WL_HOME/pkgtools:$PATH"
# the patches in rust/patches fit this version
export RUSTUP_TOOLCHAIN="${RUSTUP_TOOLCHAIN:-1.97.0}"
