# For sources that need a newer clang than the toolchain's 18 (Firefox wants 19): REAL_LLVM becomes a directory with
# clang 19 or later from the system, and the toolchain's own patched wasm-ld and compiler-rt. Sourced by recipes.
_c19=
for _v in 19 20 21; do
	[ -x "/usr/lib/llvm-$_v/bin/clang" ] && { _c19="/usr/lib/llvm-$_v/bin"; break; }
done
if [ -z "$_c19" ] && command -v clang >/dev/null && [ "$(clang -dumpversion | cut -d. -f1)" -ge 19 ]; then
	_c19=$(dirname "$(readlink -f "$(command -v clang)")")
fi
[ -n "$_c19" ] || { echo "clang 19 or later is needed (Ubuntu: apt install clang-19 llvm-19 lld-19)" >&2; return 1; }
_l18="$REAL_LLVM"
_d="$WL_OUT/clang19"
rm -rf "$_d" && mkdir -p "$_d/bin" "$_d/res/lib/wasm32-unknown-unknown" || return 1
ln -s "$("$_c19/clang" -print-resource-dir)/include" "$_d/res/include"
_rt=$("$_l18/clang" --target=wasm32-unknown-unknown -print-libgcc-file-name)
for _f in "$_rt" "$(dirname "$_rt")/wasm32-unknown-unknown/libclang_rt.builtins.a" "$(dirname "$_rt")/libclang_rt.builtins-wasm32.a"; do
	[ -f "$_f" ] && { cp "$_f" "$_d/res/lib/wasm32-unknown-unknown/libclang_rt.builtins.a"; break; }
done
cp "$_d/res/lib/wasm32-unknown-unknown/libclang_rt.builtins.a" "$_d/res/lib/libclang_rt.builtins-wasm32.a" || return 1
for _f in "$_l18"/*; do ln -s "$_f" "$_d/bin/${_f##*/}"; done
rm -f "$_d/bin/clang" "$_d/bin/clang++"
for _f in clang clang++; do
	printf '#!/bin/sh\nexec "%s" -resource-dir "%s" -B"%s" "$@"\n' "$_c19/$_f" "$_d/res" "$_d/bin" > "$_d/bin/$_f"
	chmod +x "$_d/bin/$_f"
done
export REAL_LLVM="$_d/bin" CLANG19_HOST="$_c19"
unset _c19 _v _l18 _d _rt _f
