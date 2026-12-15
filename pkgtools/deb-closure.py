#!/usr/bin/env python3
"""deb-closure.py INDEX_FILE PACKAGE... [--skip NAME,...]: the Debian packages (with their Depends and Pre-Depends,
first alternative, no Recommends) needed to run PACKAGE, from a decompressed Packages index. Prints
`name version Filename sha256 size` lines, dependencies first. Used by the x86-64 packages (mode=qemu) that ship
Debian's own binaries (recipes/firefox, recipes/libreoffice)."""
import re, sys

args = sys.argv[1:]
skip = set()
if "--skip" in args:
    i = args.index("--skip")
    skip = set(args[i + 1].split(","))
    del args[i:i + 2]
index, wanted = args[0], args[1:]

pk, provides = {}, {}
for block in open(index, encoding="utf-8").read().split("\n\n"):
    f = {}
    for m in re.finditer(r"^([A-Za-z0-9-]+): (.*(?:\n .*)*)", block, re.M):
        f[m.group(1)] = m.group(2).replace("\n ", " ")
    if "Package" not in f:
        continue
    pk[f["Package"]] = f
    for p in f.get("Provides", "").split(","):
        p = re.sub(r"\s*\(.*\)", "", p).strip()
        if p:
            provides.setdefault(p, []).append(f["Package"])

def resolve(name):
    if name in pk:
        return name
    c = provides.get(name)
    return c[0] if c else None

order, seen = [], set()
def visit(name):
    if name in seen or name in skip:
        return
    seen.add(name)
    f = pk[name]
    for field in ("Pre-Depends", "Depends"):
        for dep in f.get(field, "").split(","):
            alt = dep.split("|")[0]
            alt = re.sub(r"\s*\(.*?\)", "", alt).split(":")[0].strip()
            if not alt:
                continue
            r = resolve(alt)
            if r is None:
                print(f"deb-closure: {name}: no package for {alt}", file=sys.stderr)
                continue
            visit(r)
    order.append(name)

for w in wanted:
    r = resolve(w)
    if r is None:
        sys.exit(f"deb-closure: unknown package {w}")
    visit(r)
for n in order:
    f = pk[n]
    print(n, f["Version"], f["Filename"], f["SHA256"], f.get("Size", "0"))
