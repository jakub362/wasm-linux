#!/bin/bash
# Links Firefox into one static program: link.sh <object directory> <output>
#
# `mach build` ran with WL_LINK_LIST=1, so each "shared library" and program it made is a text file with the arguments
# of its link (pkgtools/wasm-cc). Collects the objects and archives of libxul, the libraries it uses and the firefox
# program itself (collect.py), and links them with GTK and everything below it.
# Needs the environment of a recipe (pkg-build) and gtk-env.sh.
set -e
obj=$(realpath "$1") out=$(realpath -m "$2") here=$(dirname "$(realpath "$0")")
work=$obj/wl-link
mkdir -p "$work"
export WL_LINK_LIST=0
python3 -I "$here/collect.py" "$obj" "$work/args"
$CC $CFLAGS -O2 $(pkg-config --cflags gtk+-wayland-3.0 freetype2 wayland-client) -c "$here/dlsyms.c" -o "$work/dlsyms.o"

# The libraries, each once, in the order of the search paths. libffi first: libwayland-client has an older copy in it.
libs=() rest=()
for l in -lffi $(pkg-config --static --libs libffi gtk+-3.0 gtk+-wayland-3.0 freetype2 fontconfig wayland-client |
	tr ' ' '\n' | grep '^-l' | awk '!seen[$0]++'); do
	f=
	for d in "$WL_GTK/usr/lib" "$WL_DEPS/usr/lib"; do
		if [ -f "$d/lib${l#-l}.a" ]; then f=$d/lib${l#-l}.a; break; fi
	done
	case "$l" in -lwayland-server) continue ;; esac
	if [ -n "$f" ]; then libs+=("$f"); else rest+=("$l"); fi
done
python3 -I "$WL_HOME/pkgtools/wasm-isolate.py" "$work/args" "$work/lib" "${libs[@]}"
# WASM_LINUX_MERGE_DATA: browsers take 100000 data segments at most, Firefox has 170000 objects.
WASM_LINUX_MERGE_DATA=1 WL_FPCAST=1 $CXX -Wl,--error-limit=0 -o "$out" "$work/dlsyms.o" "@$work/args" $WL_FF_LDFLAGS \
	$(for l in "${libs[@]}"; do echo "$work/lib/${l##*/}"; done) "${rest[@]}"
ls -l "$out"
