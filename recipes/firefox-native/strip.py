# strip.py <program> <output> [names]: the program without its function names, and the names in a file of their own
# ("index name" lines, for reading stack traces).
import sys


def getu(b, p):
    v = s = 0
    while True:
        c = b[p]
        p += 1
        v |= (c & 127) << s
        s += 7
        if c < 128:
            return v, p


b = memoryview(open(sys.argv[1], "rb").read())
with open(sys.argv[2], "wb") as out:
    out.write(b[:8])
    p = 8
    while p < len(b):
        start, sid = p, b[p]
        n, p = getu(b, p + 1)
        end = p + n
        if sid == 0:
            l, q = getu(b, p)
            if bytes(b[q:q + l]) == b"name":
                q += l
                while q < end and len(sys.argv) > 3:
                    kind = b[q]
                    n, q = getu(b, q + 1)
                    if kind == 1:
                        with open(sys.argv[3], "wb") as names:
                            count, r = getu(b, q)
                            for _ in range(count):
                                i, r = getu(b, r)
                                l, r = getu(b, r)
                                names.write(b"%d %s\n" % (i, bytes(b[r:r + l])))
                                r += l
                    q += n
                p = end
                continue
        out.write(b[start:end])
        p = end
