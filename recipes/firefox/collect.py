# collect.py <object directory> <output>: the objects of Firefox's link lists, see link.sh.
import os, sys

obj, out = sys.argv[1:]
MAGIC = "# link list "

# Left out: stand-ins for system libraries (we link the real ones), the parts of NSS that load the others at run time,
# the glue's copies of functions that libxul has.
SKIP = (
    "/widget/gtk/mozwayland/", "/config/external/mozinference/",
    # and second copies of files that several of the libraries have.
    "/libavcodec/log2_tab.o", "/libavcodec/reverse.o", "/nspr/libc/plvrsion.o", "/nspr/ds/plvrsion.o", "/libsoundtouch/src/rlbox_thread_locals.o",
    "/freebl/freebl_freebl/", "/freebl/freebl_freebl3/", "/freebl/freebl_freeblpriv3/",
)
ROOTS = ["dist/bin/" + n for n in ("libxul.so", "firefox", "libsoftokn3.so", "libmozavcodec.so", "libmozavutil.so")]

seen, result, missing = set(), [], []


def is_list(path):
    with open(path, "rb") as f:
        return f.read(len(MAGIC)) == MAGIC.encode()


def objects(path):
    """The files a link list names; a library that is a link list too stands for its own."""
    lines = open(path).read().split("\n")
    base = lines[0][len(MAGIC):]
    dirs, args, skip = [], lines[1:], False
    for a in list(args):
        if a.startswith("-Wl,@"):  # relative to the directory of the link
            args += open(a[5:]).read().split("\n")
        if a.startswith("-L"):
            dirs.append(os.path.normpath(os.path.join(base, a[2:])))
    for a in args:
        if skip:
            skip = False
            continue
        if a in ("-o", "-h", "-soname"):
            skip = True
            continue
        if a.startswith("-l"):
            for d in dirs:
                f = os.path.join(d, "lib" + a[2:] + ".so")
                if os.path.exists(f) and d.startswith(obj):
                    add(f)
                    break
            continue
        if a.startswith("-") or not a:
            continue
        f = os.path.normpath(os.path.join(base, a))
        if os.path.exists(f):
            add(f)
        elif f.endswith((".o", ".a", ".so")):
            missing.append(f)


def add(path):
    path = os.path.realpath(path)
    if path in seen or any(s in path for s in SKIP):
        return
    seen.add(path)
    if "/xpcom/glue/standalone/" in path and not path.endswith("nsXPCOMGlue.o"):
        return
    if is_list(path):
        objects(path)
    elif path.endswith((".o", ".a")) and path.startswith(obj):
        result.append(path)


for r in ROOTS:
    objects(os.path.join(obj, r))
if missing:
    sys.exit("missing: " + "\n".join(missing))
result.sort(key=lambda f: f.endswith(".a"))  # an archive only fills in what no object has
with open(out, "w") as f:
    f.write("\n".join(result) + "\n")
print(len(result), "objects and archives")
