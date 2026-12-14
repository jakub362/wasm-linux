#!/usr/bin/env python3
"""cmake-static-deps.py DEPS MANIFEST: make installed CMake packages usable
when everything is static.

A static library's private dependencies end up in its exported link interface
($<LINK_ONLY:Qt6::QuickWidgets>), but the package's Config file only
find_dependency()s the public ones, so a consumer that did not happen to find
the private ones itself fails with "The link interface of target
KF6::NewStuffWidgets contains: Qt6::QuickWidgets but the target was not
found" (Konsole with KNewStuff, 2026-12-13). For every *Targets.cmake in
MANIFEST (an install_manifest.txt, paths relative to DEPS), find the imported
targets its link interfaces reference that no package already finds, map each
to the installed package that defines it, and append find_dependency() calls
for those packages to the package's Config file. Idempotent.
"""
import os
import re
import sys

deps, manifest = sys.argv[1], sys.argv[2]
cmake_dir = os.path.join(deps, "usr/lib/cmake")
MARK = "# Wasm Linux (pkgtools/cmake-static-deps.py): private static dependencies"

# target -> package directory, from every installed *Targets.cmake
defines = {}
for pkg in sorted(os.listdir(cmake_dir)):
    d = os.path.join(cmake_dir, pkg)
    if not os.path.isdir(d):
        continue
    for f in os.listdir(d):
        if f.endswith("Targets.cmake"):
            text = open(os.path.join(d, f), errors="replace").read()
            for t in re.findall(r"add_library\(([A-Za-z0-9_]+::[A-Za-z0-9_]+) ", text):
                defines.setdefault(t, pkg)

targets_files = []
for line in open(manifest):
    p = line.strip()
    if p.endswith("Targets.cmake") and "/lib/cmake/" in p:
        targets_files.append(p if p.startswith(deps) else os.path.join(deps, p.lstrip("/")))

for tf in targets_files:
    pkgdir = os.path.dirname(tf)
    pkg = os.path.basename(pkgdir)
    text = open(tf, errors="replace").read()
    own = set(re.findall(r"add_library\(([A-Za-z0-9_]+::[A-Za-z0-9_]+) ", text))
    refs = set()
    for m in re.finditer(r'INTERFACE_LINK_LIBRARIES "([^"]*)"', text):
        refs.update(re.findall(r"([A-Za-z0-9_]+::[A-Za-z0-9_]+)", m.group(1)))
    need = sorted({defines[t] for t in refs - own if t in defines and defines[t] != pkg})
    if not need:
        continue
    config = None
    for name in (pkg + "Config.cmake", pkg.lower() + "-config.cmake"):
        if os.path.exists(os.path.join(pkgdir, name)):
            config = os.path.join(pkgdir, name)
            break
    if not config:
        print(f"cmake-static-deps: no Config file in {pkgdir}", file=sys.stderr)
        continue
    ctext = open(config).read()
    if MARK in ctext:
        ctext = ctext[: ctext.index(MARK)].rstrip("\n") + "\n"
    block = [MARK, "include(CMakeFindDependencyMacro)"]
    for n in need:
        block.append(f"find_dependency({n})")
    open(config, "w").write(ctext + "\n" + "\n".join(block) + "\n")
    print(f"cmake-static-deps: {pkg}: find_dependency {' '.join(need)}", file=sys.stderr)
