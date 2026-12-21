#!/usr/bin/env bash
# Wasm Linux - build everything.
#
#   ./build.sh all        fetch + toolchain + OS + packages + web (first run: ~1-3 h)
#   ./build.sh fetch      download sources (linux-wasm, LLVM, kernel, musl, BusyBox)
#   ./build.sh toolchain  build the patched LLVM (clang + wasm-ld)
#   ./build.sh os         kernel (with the extra config), musl, BusyBox, initramfs
#   ./build.sh packages   compile every recipe with pkg-build + pack the repo
#   ./build.sh compiler   pack the on-device compiler (YoWASP clang + our sysroot)
#   ./build.sh web        assemble the website in out/web
#   ./build.sh serve      serve out/web on http://127.0.0.1:8000 with the right headers
#
# Settings (environment): LW_WORKSPACE (default ~/lw), LW_ROOT (default ~/src/linux-wasm),
# JOBS (default: all cores).

set -euo pipefail

WL_HOME="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export LW_WORKSPACE="${LW_WORKSPACE:-$HOME/lw}"
export LW_ROOT="${LW_ROOT:-$HOME/src/linux-wasm}"
export LW_VARIANT=wasm32_nommu
LW_REV=3103d5c
JOBS="${JOBS:-$(nproc)}"
OUT="$WL_HOME/out"
SRC="$LW_WORKSPACE/src"
INSTALL="$LW_WORKSPACE/install"

log() { printf '\033[1;33m[wasm-linux]\033[0m %s\n' "$*"; }

check_tools() {
	local missing="" t
	for t in git cmake ninja meson pkg-config patch python3 gcc g++ make flex bison bc rsync cpio gzip unzip curl gperf glib-compile-resources; do
		command -v "$t" > /dev/null || missing="$missing $t"
	done
	if [ -n "$missing" ]; then
		echo "Missing build tools:$missing" >&2
		echo "Fedora:        sudo dnf install -y git cmake ninja-build meson pkgconf-pkg-config patch python3 gcc gcc-c++ make flex bison bc rsync cpio gzip unzip curl expat-devel xkeyboard-config hwdata gperf glib2-devel" >&2
		echo "Ubuntu/Debian: sudo apt install -y git cmake ninja-build meson pkg-config patch python3 build-essential flex bison bc rsync cpio gzip unzip curl libexpat1-dev xkb-data hwdata gperf libglib2.0-dev-bin" >&2
		echo "(meson 1.4 or newer: pip install --user meson)" >&2
		exit 1
	fi
}
check_tools

lw() {
	LW_JOBS_LLVM_COMPILE="$JOBS" LW_JOBS_LLVM_LINK="${LINK_JOBS:-2}" \
	LW_JOBS_KERNEL_COMPILE="$JOBS" LW_JOBS_MUSL_COMPILE="$JOBS" LW_JOBS_BUSYBOX_COMPILE="$JOBS" \
		"$LW_ROOT/linux-wasm.sh" "$@"
}

# git clone with a mirror fallback (some networks block git.musl-libc.org).
clone() { # clone <dir> <branch> <url> [mirror]
	local dir="$1" branch="$2" url="$3" mirror="${4:-}"
	[ -d "$dir/.git" ] && return 0
	rm -rf "$dir"
	git clone -q -b "$branch" --depth 1 --single-branch --no-tags "$url" "$dir" && return 0
	[ -n "$mirror" ] || return 1
	log "falling back to mirror $mirror"
	rm -rf "$dir"
	git clone -q -b "$branch" --depth 1 --single-branch --no-tags "$mirror" "$dir"
}

apply_patch_once() { # apply_patch_once <repo> <patch>
	# Already applied if it can be reversed cleanly.
	git -C "$1" apply --reverse --check "$2" 2>/dev/null && return 0
	git -C "$1" -c user.email=wasm-linux@localhost -c user.name=wasm-linux am -q < "$2"
}

apply_local_patches() {
	local p
	for p in "$WL_HOME"/kernel/patches/*.patch; do apply_patch_once "$SRC/kernel" "$p"; done
	for p in "$WL_HOME"/patches/busybox/*.patch; do apply_patch_once "$SRC/busybox" "$p"; done
	for p in "$WL_HOME"/patches/llvm/*.patch; do apply_patch_once "$SRC/llvm" "$p"; done
	for p in "$WL_HOME"/patches/musl/*.patch; do apply_patch_once "$SRC/musl" "$p"; done
	for p in "$WL_HOME"/patches/linux-wasm/*.patch; do apply_patch_once "$LW_ROOT" "$p"; done
}

do_fetch() {
	mkdir -p "$(dirname "$LW_ROOT")" "$SRC"
	[ -d "$LW_ROOT/.git" ] || git clone -q https://github.com/joelseverin/linux-wasm.git "$LW_ROOT"
	# The linux-wasm commit this repo is built and tested against.
	git -C "$LW_ROOT" checkout -q "$LW_REV"
	log "fetching LLVM (big)"
	clone "$SRC/llvm" wasm-18.1.2 https://github.com/joelseverin/llvm.git
	log "fetching kernel (big)"
	clone "$SRC/kernel" wasm-7.0 https://github.com/joelseverin/linux.git
	log "fetching musl"
	clone "$SRC/musl" v1.2.5 https://git.musl-libc.org/git/musl https://github.com/kraj/musl.git
	apply_patch_once "$SRC/musl" "$LW_ROOT/patches/musl/0001-NOMERGE-Hacks-to-get-Linux-Wasm-to-compile-minimal-a.patch"
	log "fetching BusyBox"
	clone "$SRC/busybox" 1_36_1 https://git.busybox.net/busybox https://github.com/mirror/busybox.git
	apply_patch_once "$SRC/busybox" "$LW_ROOT/patches/busybox/0001-NOMERGE-Hacks-to-build-Wasm-Linux-arch-minimal-and-i.patch"
	log "applying local patches"
	apply_local_patches
}

do_toolchain() {
	# Same configuration as linux-wasm.sh build-llvm, minus parts nobody uses here
	# (static analyzer, ARC migrator, benchmarks, examples), and only the tools the
	# Wasm build needs get built and installed. Cuts the build by more than half.
	log "building LLVM toolchain (clang, wasm-ld, binutils)"
	local b="$LW_WORKSPACE/build/llvm"
	mkdir -p "$b"
	cmake -G Ninja \
		"-DCMAKE_INSTALL_PREFIX=$INSTALL/llvm" \
		"-B$b" \
		-DCMAKE_BUILD_TYPE=Release \
		-DLLVM_TARGETS_TO_BUILD="WebAssembly" \
		-DLLVM_ENABLE_PROJECTS="clang;lld" \
		-DLLVM_ENABLE_RUNTIMES="compiler-rt" \
		-DCOMPILER_RT_BAREMETAL_BUILD=Yes \
		-DCOMPILER_RT_BUILD_XRAY=No \
		-DCOMPILER_RT_INCLUDE_TESTS=No \
		-DCOMPILER_RT_HAS_FPIC_FLAG=No \
		-DCOMPILER_RT_ENABLE_IOS=No \
		-DCOMPILER_RT_BUILD_CRT=No \
		-DCOMPILER_RT_BUILD_BUILTINS=No \
		-DCOMPILER_RT_DEFAULT_TARGET_ONLY=Yes \
		-DLLVM_DEFAULT_TARGET_TRIPLE="wasm32-unknown-unknown" \
		-DLLVM_ENABLE_ASSERTIONS=1 \
		-DLLVM_PARALLEL_LINK_JOBS="${LINK_JOBS:-2}" \
		-DLLVM_PARALLEL_COMPILE_JOBS="$JOBS" \
		-DCLANG_ENABLE_STATIC_ANALYZER=OFF \
		-DCLANG_ENABLE_ARCMT=OFF \
		-DLLVM_INCLUDE_BENCHMARKS=OFF \
		-DLLVM_INCLUDE_EXAMPLES=OFF \
		"$SRC/llvm/llvm"
	ninja -C "$b" -j "$JOBS" \
		install-clang install-clang-resource-headers install-lld \
		install-llvm-ar install-llvm-ranlib install-llvm-nm install-llvm-objcopy \
		install-llvm-strip install-llvm-objdump install-llvm-readobj install-llvm-readelf \
		install-llvm-config
	ninja -C "$b" -j "$JOBS" install-runtimes install-builtins
}

apply_kernel_config() {
	local defconfig="$SRC/kernel/arch/wasm/configs/${LW_VARIANT}_defconfig" line
	grep -E '^(CONFIG_|# CONFIG_[A-Z0-9_]+ is not set)' "$WL_HOME/kernel/wasm-linux.config" | while read -r line; do
		grep -qxF "$line" "$defconfig" || echo "$line" >> "$defconfig"
	done
}

do_os() {
	apply_kernel_config
	log "building kernel, musl, BusyBox"
	lw build-kernel
	lw build-musl
	lw build-busybox-kernel-headers
	lw build-busybox
	log "building system image"
	local stage="$OUT/system-stage"
	rm -rf "$stage" && mkdir -p "$stage" "$OUT"
	cp "$LW_ROOT/patches/initramfs/initramfs-base.cpio" "$OUT/initramfs.cpio"
	(cd "$INSTALL/busybox-$LW_VARIANT" && find . | cpio --quiet -o -H newc -A -R 0:0 -O "$OUT/initramfs.cpio")
	cp -a "$WL_HOME/rootfs/." "$stage/"
	chmod 755 "$stage/init" "$stage/usr/bin/pkg" "$stage/usr/libexec/pkg/x86_64-runner"
	(cd "$stage" && find . | cpio --quiet -o -H newc -A -R 0:0 -O "$OUT/initramfs.cpio")
	gzip -9 -f "$OUT/initramfs.cpio"
	log "system image: $OUT/initramfs.cpio.gz"
}

do_packages() {
	WL_OUT="$OUT" "$WL_HOME/pkgtools/pkg-build" all
	WL_OUT="$OUT" "$WL_HOME/pkgtools/pkg-build" image
}

YOWASP_CLANG_VERSION=21.1.4-3

# On-device compiler assets: YoWASP clang/lld (LLVM compiled to WebAssembly) stored gzipped
# (Cloudflare Pages allows 25 MiB per file), plus a sysroot with our musl, compiler-rt and libwlrt.
do_toolchain_web() {
	local tc="$OUT/toolchain" dl="$OUT/downloads/yowasp"
	rm -rf "$tc" && mkdir -p "$tc" "$dl"
	if [ ! -f "$dl/package/gen/bundle.js" ]; then
		(cd "$dl" && npm pack "@yowasp/clang@$YOWASP_CLANG_VERSION" --silent && tar xzf yowasp-clang-*.tgz)
	fi
	cp "$dl/package/gen/bundle.js" "$tc/"
	for f in llvm.core.wasm llvm.core2.wasm llvm.core3.wasm llvm.core4.wasm llvm-resources.tar; do
		gzip -9 -c "$dl/package/gen/$f" > "$tc/$f.gz"
	done
	local sr="$OUT/sysroot-stage"
	rm -rf "$sr" && mkdir -p "$sr/lib"
	cp -a "$INSTALL/musl-$LW_VARIANT/." "$sr/"
	# Linux uapi headers, without overwriting musl's (same order as wasm-cc's -idirafter).
	cp -an "$INSTALL/kernel-$LW_VARIANT/include/." "$sr/include/"
	cp "$INSTALL/llvm/lib/clang/18/lib/wasm32-unknown-unknown/libclang_rt.builtins.a" "$sr/lib/"
	cp "$OUT/rt/libwlrt.a" "$sr/lib/"
	cp "$WL_HOME/pkgtools/rt/wl_setjmp.h" "$sr/include/"
	tar -C "$sr" --owner=0 --group=0 -cf - . | gzip -9 > "$tc/wl-sysroot.tar.gz"
	log "on-device compiler assets: $tc ($(du -sh "$tc" | cut -f1))"
}

do_web() {
	local web="$OUT/web"
	rm -rf "$web" && mkdir -p "$web"
	cp "$LW_ROOT"/runtime/{xterm.js,xterm.css} "$web/"
	# Our copies of linux.js / linux-worker.js add the __wl_host_call bridge.
	cp "$WL_HOME"/web/{index.html,_headers,coi-serviceworker.min.js,linux.js,linux-worker.js,cc-worker.js,display-worker.js} "$web/"
	if [ -d "$OUT/toolchain" ]; then
		cp -r "$OUT/toolchain" "$web/toolchain"
	fi
	cp "$INSTALL/kernel-$LW_VARIANT/vmlinux.wasm" "$web/vmlinux.wasm"
	cp "$OUT/initramfs.cpio.gz" "$web/"
	cp "$OUT/pkg-repo.cpio.gz" "$web/"
	cp -r "$OUT/pkgs" "$web/pkgs"
	log "website ready in $web (upload this folder to Cloudflare Pages)"
}

do_serve() {
	cd "$OUT/web"
	log "open http://127.0.0.1:8000 in Chrome"
	python3 "$LW_ROOT/runtime/server.py" 8000
}

case "${1:-}" in
	fetch)     do_fetch ;;
	toolchain) do_toolchain ;;
	os)        do_os ;;
	packages)  do_packages ;;
	web)       do_web ;;
	compiler)  do_toolchain_web ;;
	serve)     do_serve ;;
	all)       do_fetch; do_toolchain; do_os; do_packages; do_toolchain_web; do_web ;;
	*)         sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
