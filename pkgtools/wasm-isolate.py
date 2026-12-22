# wasm-isolate.py <main list> <output directory> <archive>...
#
# For a program that has its own copy of libraries that its other libraries use too (Firefox has cairo, pixman, expat,
# harfbuzz... and GTK needs those). With shared libraries each side finds its own; in one static program they are
# "duplicate symbols", or worse, one side silently gets the other version. This copies the archives and renames, in
# all of them, every symbol that the main objects (a file with their paths) define as well: wl_sys_<name>.
import os, shutil, subprocess, sys

FUNCTION, DATA, GLOBAL, SECTION, EVENT, TABLE = range(6)
WEAK, LOCAL, UNDEFINED, EXPLICIT = 1, 2, 0x10, 0x40
PREFIX = b"wl_sys_"


def getu(b, p):
    v = s = 0
    while True:
        c = b[p]
        p += 1
        v |= (c & 127) << s
        s += 7
        if c < 128:
            return v, p


def putu(v):
    r = bytearray()
    while True:
        c = v & 127
        v >>= 7
        r.append(c | (128 if v else 0))
        if not v:
            return bytes(r)


def sections(b):
    """(id, start of the section, start of its contents, end)"""
    p = 8
    while p < len(b):
        start = p
        sid = b[p]
        n, p = getu(b, p + 1)
        yield sid, start, p, p + n
        p += n


def imports(b, p):
    """Names of the imported functions, globals, events and tables, by kind."""
    r = {0: [], 1: [], 3: [], 4: []}
    n, p = getu(b, p)
    for _ in range(n):
        l, p = getu(b, p)
        p += l
        l, p = getu(b, p)
        name = b[p:p + l]
        p += l
        kind = b[p]
        p += 1
        if kind == 0:
            _, p = getu(b, p)
        elif kind in (1, 2):
            if kind == 1:
                p += 1
            f, p = getu(b, p)
            _, p = getu(b, p)
            if f & 1:
                _, p = getu(b, p)
        elif kind == 3:
            p += 2
        elif kind == 4:
            _, p = getu(b, p + 1)
        if kind in r:
            r[kind].append(name)
    return r


IMPORT_KIND = {FUNCTION: 0, GLOBAL: 3, EVENT: 4, TABLE: 1}


def symbols(b, rename=None):
    """The symbols of an object: [(name, flags)]. With rename: the object with those symbols renamed."""
    imp, out = None, []
    for sid, start, p, end in sections(b):
        if sid == 2:
            imp = imports(b, p)
        if sid != 0:
            continue
        l, p = getu(b, p)
        if b[p:p + l] != b"linking":
            continue
        p += l
        version, p = getu(b, p)
        if version != 2:
            sys.exit("unknown version of the linking section")
        info = bytearray()  # the subsections, changed
        while p < end:
            sub = p
            kind = b[p]
            n, p = getu(b, p + 1)
            body, p = p, p + n
            if kind == 7 and rename:
                # COMDAT groups (C++ templates, inline functions): the linker keeps the first with a name
                count, q = getu(b, body)
                new = bytearray(putu(count))
                for _ in range(count):
                    l, q = getu(b, q)
                    new += putu(len(PREFIX) + l) + PREFIX + b[q:q + l]
                    q += l
                    at = q
                    _, q = getu(b, q)
                    n, q = getu(b, q)
                    for _ in range(2 * n):
                        _, q = getu(b, q)
                    new += b[at:q]
                info += bytes([kind]) + putu(len(new)) + new
                continue
            if kind != 8:
                info += b[sub:p]
                continue
            count, q = getu(b, body)
            new = bytearray(putu(count))
            for _ in range(count):
                at = q
                k = b[q]
                flags, q = getu(b, q + 1)
                if k == DATA:
                    l, q = getu(b, q)
                    name, rest = b[q:q + l], q + l
                    q = rest
                    if not flags & UNDEFINED:
                        for _ in range(3):
                            _, q = getu(b, q)
                    pre = bytes([k]) + putu(flags)
                elif k == SECTION:
                    _, q = getu(b, q)
                    new += b[at:q]
                    continue
                else:
                    index, q = getu(b, q)
                    if flags & UNDEFINED and not flags & EXPLICIT:
                        name = imp[IMPORT_KIND[k]][index]
                    else:
                        l, q = getu(b, q)
                        name = b[q:q + l]
                        q += l
                    rest = q
                    pre = bytes([k]) + putu(flags | (EXPLICIT if flags & UNDEFINED else 0)) + putu(index)
                out.append((name, flags))
                if rename and not flags & LOCAL and name in rename:
                    name = PREFIX + name
                    new += pre + putu(len(name)) + name + b[rest:q]
                else:
                    new += b[at:q]
            info += bytes([kind]) + putu(len(new)) + new
        if rename:
            payload = putu(7) + b"linking" + putu(2) + info
            return b[:start] + b"\0" + putu(len(payload)) + payload + b[end:]
    return b if rename else out


def members(path):
    """The objects of an archive (thin ones too), or the object itself."""
    with open(path, "rb") as f:
        b = f.read()
    if b[:4] == b"\0asm":
        yield b
        return
    thin = b[:8] == b"!<thin>\n"
    if not thin and b[:8] != b"!<arch>\n":
        sys.exit(path + ": not an object or archive")
    p, names = 8, b""
    while p + 60 <= len(b):
        name, size = b[p:p + 16].rstrip(), int(b[p + 48:p + 58])
        p += 60
        if name in (b"/", b"/SYM64/"):
            pass
        elif name == b"//":
            names = b[p:p + size]
        elif thin:
            if name[:1] == b"/":
                o = int(name[1:])
                name = names[o:names.index(b"\n", o)]
            yield open(os.path.join(os.path.dirname(path), name.rstrip(b"/").decode()), "rb").read()
            continue
        elif b[p:p + 4] == b"\0asm":
            yield b[p:p + size]
        p += size + (size & 1)


def defined(objects):
    return {n for b in objects for n, f in symbols(b) if not f & (LOCAL | UNDEFINED)}


def main():
    listing, out, archives = sys.argv[1], sys.argv[2], sys.argv[3:]
    ours = set()
    for path in open(listing).read().split():
        ours |= defined(members(path))
    loaded = {a: list(members(a)) for a in archives}
    both = ours & set().union(*(defined(m) for m in loaded.values()))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    for a, objs in loaded.items():
        work = os.path.join(out, "o")
        os.makedirs(work)
        files = []
        for i, b in enumerate(objs):
            files.append(os.path.join(work, f"{i}.o"))
            with open(files[-1], "wb") as f:
                f.write(symbols(b, both))
        with open(work + "/list", "w") as f:
            f.write("\n".join(files))
        subprocess.check_call([os.environ.get("AR", "llvm-ar"), "rcs", os.path.join(out, os.path.basename(a)), "@" + work + "/list"])
        shutil.rmtree(work)
    print(f"{len(both)} symbols that both sides define, renamed in {len(archives)} archives")
    with open(os.path.join(out, "renamed"), "wb") as f:
        f.write(b"\n".join(sorted(both)) + b"\n")


main()
