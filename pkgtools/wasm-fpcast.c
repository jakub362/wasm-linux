/*
 * wasm-fpcast in.wasm out.wasm: lets a program call functions through pointers cast to another type (docs/GTK.md).
 *
 * Wasm compares types in every indirect call and traps when they differ. C code gets away with a cast everywhere
 * else: extra arguments are ignored, missing ones are garbage. This gives such calls the same meaning:
 *
 *   - Each function in the table gets a wrapper of one common type, N 64-bit integers in and one out. It turns them
 *     into what the function takes (the low bits of an integer, the bits of a float) and its result back. The
 *     wrappers are in a second table, in the same order.
 *   - Each indirect call goes to a helper for its type. When the function really has that type (ref.test) it is
 *     called as usual, otherwise through its wrapper.
 *
 * Binaryen's fpcast-emu does the same with the wrappers in the first table, so every call pays for the conversion,
 * and it holds the whole program in memory in its own form, many times the file's size. This only copies the file:
 * a function body is walked to find the calls, and new types and functions are added at the end, so no index changes.
 *
 * It also splits __wasm_apply_data_relocs when it is too big: one store for each pointer in the data, 9 MB of code in
 * Firefox, where V8 takes 7.6 MB for a function at most.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N 24		/* what xptcall in Firefox and our libffi call with */
#define I32 0x7f
#define I64 0x7e
#define F32 0x7d
#define F64 0x7c

typedef uint8_t u8;
typedef uint32_t u32;

static void die(const char *f, ...)
{
	va_list a;
	va_start(a, f);
	fputs("wasm-fpcast: ", stderr);
	vfprintf(stderr, f, a);
	fputc('\n', stderr);
	exit(1);
}

struct buf { u8 *p; size_t n, cap; };

static void put(struct buf *b, const void *p, size_t n)
{
	if (b->n + n > b->cap) {
		b->cap = (b->n + n) * 3 / 2 + 64;
		if (!(b->p = realloc(b->p, b->cap)))
			die("out of memory");
	}
	memcpy(b->p + b->n, p, n);
	b->n += n;
}
static void put1(struct buf *b, int c) { u8 v = c; put(b, &v, 1); }
static void putu(struct buf *b, uint64_t v)
{
	do {
		put1(b, (v & 127) | (v > 127 ? 128 : 0));
		v >>= 7;
	} while (v);
}
static void puts33(struct buf *b, int64_t v)
{
	for (;;) {
		int c = v & 127;
		v >>= 7;
		if ((v == 0 && !(c & 64)) || (v == -1 && (c & 64))) {
			put1(b, c);
			return;
		}
		put1(b, c | 128);
	}
}

struct rd { const u8 *p, *end; };

static u8 get1(struct rd *r)
{
	if (r->p >= r->end)
		die("unexpected end of the file");
	return *r->p++;
}
static uint64_t getu(struct rd *r)
{
	uint64_t v = 0;
	int s = 0;
	u8 c;
	do {
		c = get1(r);
		if (s < 64)
			v |= (uint64_t)(c & 127) << s;
		s += 7;
	} while (c & 128);
	return v;
}
static void skip(struct rd *r, size_t n)
{
	if ((size_t)(r->end - r->p) < n)
		die("unexpected end of the file");
	r->p += n;
}

struct type { const u8 *params, *results; u32 np, nr; };

static struct type *types;
static u32 ntypes, nimports, nfuncs, ntables, *functype, nelems, *elems;
static u32 *helper;		/* by type: 1 + number of its helper, 0 if none */
static u32 *helpers, nhelpers;
static int64_t base_global = -1;	/* the global with the table's offset */
static uint64_t base_const;
static u32 firsthelper, ncalls;

static void memarg(struct rd *r)
{
	if (getu(r) & 0x40)
		getu(r);
	getu(r);
}

/* Skips the immediates of the instruction op. */
static void immediates(struct rd *r, int op)
{
	uint64_t n;

	switch (op) {
	case 0x02: case 0x03: case 0x04: case 0x06:		/* block, loop, if, try */
	case 0x07: case 0x08: case 0x09: case 0x18:		/* catch, throw, rethrow, delegate */
	case 0x0c: case 0x0d: case 0x10: case 0x12: case 0x14: case 0x15:
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26:
	case 0x3f: case 0x40: case 0x41: case 0x42: case 0xd0: case 0xd2:
		getu(r);
		return;
	case 0x0e:
		for (n = getu(r) + 1; n; n--)
			getu(r);
		return;
	case 0x11: case 0x13:
		getu(r);
		getu(r);
		return;
	case 0x1c:
		for (n = getu(r); n; n--)
			getu(r);
		return;
	case 0x1f:						/* try_table */
		getu(r);
		for (n = getu(r); n; n--) {
			if (get1(r) < 2)
				getu(r);
			getu(r);
		}
		return;
	case 0x43: skip(r, 4); return;
	case 0x44: skip(r, 8); return;
	case 0xfc:
		n = getu(r);
		if (n < 8)
			return;
		if (n > 17)
			die("unknown instruction fc %u", (unsigned)n);
		getu(r);
		if (n == 8 || n == 10 || n == 12 || n == 14)
			getu(r);
		return;
	case 0xfd:
		n = getu(r);
		if (n <= 11 || n == 92 || n == 93)
			memarg(r);
		else if (n == 12 || n == 13)
			skip(r, 16);
		else if (n >= 21 && n <= 34)
			skip(r, 1);
		else if (n >= 84 && n <= 91) {
			memarg(r);
			skip(r, 1);
		}
		return;
	case 0xfe:
		if (getu(r) == 3)
			skip(r, 1);
		else
			memarg(r);
		return;
	}
	if (op >= 0x28 && op <= 0x3e)
		memarg(r);
	else if (!(op <= 0x01 || op == 0x05 || op == 0x0a || op == 0x0b || op == 0x0f || op == 0x19 || op == 0x1a ||
		   op == 0x1b || (op >= 0x45 && op <= 0xc4) || op == 0xd1 || op == 0xd3))
		die("unknown instruction %02x", op);
}

/* Can the type be passed as the common one? */
static int simple(const struct type *t)
{
	if (t->np > N || t->nr > 1)
		return 0;
	for (u32 i = 0; i < t->np; i++)
		if (t->params[i] < F64 || t->params[i] > I32)
			return 0;
	return !t->nr || (t->results[0] >= F64 && t->results[0] <= I32);
}

/* Copies a body and sends its indirect calls to the helpers. */
static void body(struct rd *r, struct buf *b)
{
	const u8 *from = r->p;
	uint64_t n;

	for (n = getu(r); n; n--) {
		getu(r);
		if (get1(r) == 0x63 || r->p[-1] == 0x64)
			getu(r);
	}
	while (r->p < r->end) {
		const u8 *at = r->p;
		int op = get1(r);

		if (op == 0x11 || op == 0x13) {
			u32 t = getu(r), table = getu(r);

			if (table)
				die("a call through table %u", table);
			if (!simple(&types[t]))			/* SIMD: always the right type */
				continue;
			if (!helper[t]) {
				helpers = realloc(helpers, (nhelpers + 1) * sizeof *helpers);
				helpers[nhelpers++] = t;
				helper[t] = nhelpers;
			}
			put(b, from, at - from);
			put1(b, op - 1);			/* call or return_call */
			putu(b, firsthelper + helper[t] - 1);
			from = r->p;
			ncalls++;
		} else {
			immediates(r, op);
		}
	}
	put(b, from, r->end - from);
}

/*
 * A function too big for a browser. Only one made of nothing but stores of computed addresses (what the linker
 * generates) can be split: between two stores the stack is empty.
 */
#define TOO_BIG (4 << 20)
#define PART (1 << 20)

static struct { u32 func; const u8 *p; size_t n; } *parts;
static u32 nparts, firstpart;

static void split(u32 func, struct rd r)
{
	const u8 *from;

	if (getu(&r))
		die("function %u is too big, and has local variables", func);
	from = r.p;
	while (r.p < r.end) {
		int op = get1(&r), last = r.p == r.end;

		if (op != 0x23 && op != 0x41 && op != 0x6a && op != 0x36 && !(op == 0x0b && last))
			die("function %u is too big, and has instruction %02x", func, op);
		immediates(&r, op);
		if (last || (op == 0x36 && r.p - from >= PART)) {
			parts = realloc(parts, (nparts + 1) * sizeof *parts);
			parts[nparts].func = func;
			parts[nparts].p = from;
			parts[nparts++].n = r.p - from - last;
			from = r.p;
		}
	}
}

static void to64(struct buf *b, int t)
{
	if (t == F32)
		put1(b, 0xbc);		/* i32.reinterpret_f32 */
	if (t == F32 || t == I32)
		put1(b, 0xad);		/* i64.extend_i32_u */
	if (t == F64)
		put1(b, 0xbd);		/* i64.reinterpret_f64 */
}
static void from64(struct buf *b, int t)
{
	if (t == F32 || t == I32)
		put1(b, 0xa7);		/* i32.wrap_i64 */
	if (t == F32)
		put1(b, 0xbe);
	if (t == F64)
		put1(b, 0xbf);
}

static void wrapper(struct buf *out, u32 func)
{
	const struct type *t = &types[functype[func]];
	struct buf b = {0};

	put1(&b, 0);
	if (simple(t)) {
		for (u32 i = 0; i < t->np; i++) {
			put1(&b, 0x20);
			putu(&b, i);
			from64(&b, t->params[i]);
		}
		put1(&b, 0x10);
		putu(&b, func);
		if (t->nr)
			to64(&b, t->results[0]);
		else
			put(&b, "\x42\x00", 2);
	} else {
		put1(&b, 0x00);		/* unreachable */
	}
	put1(&b, 0x0b);
	putu(out, b.n);
	put(out, b.p, b.n);
	free(b.p);
}

static void helperbody(struct buf *out, u32 ti, u32 common, u32 table2)
{
	const struct type *t = &types[ti];
	struct buf b = {0};
	u32 i;

	put1(&b, 0);
	put1(&b, 0x20); putu(&b, t->np);
	put(&b, "\x25\x00", 2);				/* table.get 0 */
	put(&b, "\xfb\x14", 2); puts33(&b, ti);		/* ref.test (ref ti) */
	put(&b, "\x04\x40", 2);				/* if */
	for (i = 0; i <= t->np; i++) {
		put1(&b, 0x20); putu(&b, i);
	}
	put1(&b, 0x11); putu(&b, ti); put1(&b, 0);
	put(&b, "\x0f\x0b", 2);			/* return, end */
	for (i = 0; i < t->np; i++) {
		put1(&b, 0x20); putu(&b, i);
		to64(&b, t->params[i]);
	}
	for (; i < N; i++)
		put(&b, "\x42\x00", 2);
	put1(&b, 0x20); putu(&b, t->np);
	if (base_global >= 0) {
		put1(&b, 0x23); putu(&b, base_global);
	} else {
		put1(&b, 0x41); puts33(&b, base_const);
	}
	put1(&b, 0x6b);				/* i32.sub */
	put1(&b, 0x11); putu(&b, common); putu(&b, table2);
	if (t->nr)
		from64(&b, t->results[0]);
	else
		put1(&b, 0x1a);			/* drop */
	put1(&b, 0x0b);
	putu(out, b.n);
	put(out, b.p, b.n);
	free(b.p);
}

static void section(FILE *f, int id, const struct buf *count, const struct buf *data)
{
	struct buf h = {0};
	size_t n = (count ? count->n : 0) + data->n;

	put1(&h, id);
	putu(&h, n);
	if (count)
		put(&h, count->p, count->n);
	if (fwrite(h.p, 1, h.n, f) != h.n || fwrite(data->p, 1, data->n, f) != data->n)
		die("can't write");
	free(h.p);
}

static void counted(FILE *f, int id, u32 n, const struct buf *data)
{
	struct buf c = {0};
	putu(&c, n);
	section(f, id, &c, data);
	free(c.p);
}

static void limits(struct rd *r)
{
	int f = getu(r);
	getu(r);
	if (f & 1)
		getu(r);
}

int main(int argc, char **argv)
{
	if (argc != 3)
		die("usage: wasm-fpcast in.wasm out.wasm");
	FILE *in = fopen(argv[1], "rb"), *out;
	if (!in)
		die("can't read %s", argv[1]);
	fseek(in, 0, SEEK_END);
	size_t size = ftell(in);
	rewind(in);
	u8 *file = malloc(size);
	if (!file || fread(file, 1, size, in) != size || size < 8 || memcmp(file, "\0asm\1\0\0\0", 8))
		die("%s is not a Wasm module", argv[1]);
	fclose(in);

	struct rd sec[64], r = { file + 8, file + size };
	int ids[64], nsec = 0, i, have[14] = {0};
	while (r.p < r.end) {
		if (nsec == 64)
			die("too many sections");
		ids[nsec] = get1(&r);
		size_t n = getu(&r);
		sec[nsec].p = r.p;
		skip(&r, n);
		sec[nsec].end = r.p;
		if (ids[nsec] > 13)
			die("unknown section %d", ids[nsec]);
		have[ids[nsec]]++;
		nsec++;
	}

	u32 n, k;
	for (i = 0; i < nsec; i++) {
		r = sec[i];
		switch (ids[i]) {
		case 1:
			ntypes = getu(&r);
			types = calloc(ntypes, sizeof *types);
			helper = calloc(ntypes, sizeof *helper);
			for (k = 0; k < ntypes; k++) {
				if (get1(&r) != 0x60)
					die("type %u is not a plain function type", k);
				types[k].np = getu(&r); types[k].params = r.p; skip(&r, types[k].np);
				types[k].nr = getu(&r); types[k].results = r.p; skip(&r, types[k].nr);
			}
			break;
		case 2:
			for (n = getu(&r); n; n--) {
				skip(&r, getu(&r));
				skip(&r, getu(&r));
				switch (get1(&r)) {
				case 0:
					functype = realloc(functype, (nimports + 1) * sizeof *functype);
					functype[nimports++] = getu(&r);
					break;
				case 1: get1(&r); limits(&r); ntables++; break;
				case 2: limits(&r); break;
				case 3: get1(&r); get1(&r); break;
				case 4: get1(&r); getu(&r); break;
				}
			}
			break;
		case 3:
			nfuncs = getu(&r);
			functype = realloc(functype, (nimports + nfuncs) * sizeof *functype);
			for (k = 0; k < nfuncs; k++)
				functype[nimports + k] = getu(&r);
			break;
		case 4:
			ntables += getu(&r);
			break;
		case 9:
			if (getu(&r) != 1 || getu(&r) != 0)
				die("expected one element segment, for table 0");
			k = get1(&r);
			if (k == 0x23)
				base_global = getu(&r);
			else if (k == 0x41)
				base_const = getu(&r);
			else
				die("unknown offset of the element segment");
			if (get1(&r) != 0x0b)
				die("unknown offset of the element segment");
			nelems = getu(&r);
			elems = malloc((nelems + 1) * sizeof *elems);
			for (k = 0; k < nelems; k++)
				elems[k] = getu(&r);
			break;
		}
	}
	if (!nelems || !nfuncs || !ntypes) {		/* nothing to call indirectly */
		if (!(out = fopen(argv[2], "wb")) || fwrite(file, 1, size, out) != size || fclose(out))
			die("can't write %s", argv[2]);
		return 0;
	}

	/* wrappers come first, one per function; then the helpers, whose number is known after the walk */
	u32 *wrap = calloc(nimports + nfuncs, sizeof *wrap), *wrapped = malloc(nelems * sizeof *wrapped), nwrap = 0;
	for (k = 0; k < nelems; k++)
		if (!wrap[elems[k]]) {
			wrapped[nwrap++] = elems[k];
			wrap[elems[k]] = nwrap;
		}
	u32 firstwrap = nimports + nfuncs, common = ntypes, table2 = ntables;
	struct buf code = {0}, one = {0}, s;
	for (i = 0; i < nsec; i++) {
		if (ids[i] != 10)
			continue;
		r = sec[i];
		for (n = getu(&r), k = 0; k < n; k++) {
			struct rd f;
			size_t len = getu(&r);
			f.p = r.p;
			skip(&r, len);
			f.end = r.p;
			if (len > TOO_BIG)
				split(k, f);
		}
	}
	firstpart = firstwrap + nwrap;
	firsthelper = firstpart + nparts;

	for (i = 0; i < nsec; i++) {
		if (ids[i] != 10)
			continue;
		r = sec[i];
		if (getu(&r) != nfuncs)
			die("function and code sections don't match");
		code.cap = sec[i].end - sec[i].p + ((size_t)nwrap << 6) + 65536;
		if (!(code.p = malloc(code.cap)))
			die("out of memory");
		for (k = 0; k < nfuncs; k++) {
			struct rd f;
			size_t len = getu(&r);
			f.p = r.p;
			skip(&r, len);
			f.end = r.p;
			one.n = 0;
			if (len > TOO_BIG) {
				put1(&one, 0);
				for (u32 j = 0; j < nparts; j++)
					if (parts[j].func == k) {
						put1(&one, 0x10);
						putu(&one, firstpart + j);
					}
				put1(&one, 0x0b);
			} else {
				body(&f, &one);
			}
			putu(&code, one.n);
			put(&code, one.p, one.n);
		}
	}
	for (k = 0; k < nwrap; k++)
		wrapper(&code, wrapped[k]);
	for (k = 0; k < nparts; k++) {
		putu(&code, parts[k].n + 2);
		put1(&code, 0);
		put(&code, parts[k].p, parts[k].n);
		put1(&code, 0x0b);
	}
	for (k = 0; k < nhelpers; k++)
		helperbody(&code, helpers[k], common, table2);

	if (!(out = fopen(argv[2], "wb")) || fwrite(file, 1, 8, out) != 8)
		die("can't write %s", argv[2]);
	int tabledone = 0;
	for (i = 0; i < nsec; i++) {
		/* the table section goes after functions (3) and before memories (5) */
		if (!tabledone && ids[i] != 0 && ids[i] > 3 && ids[i] != 4) {
			memset(&s, 0, sizeof s);
			put1(&s, 0x70); put1(&s, 1); putu(&s, nelems); putu(&s, nelems);
			counted(out, 4, 1, &s);
			tabledone = 1;
		}
		r = sec[i];
		memset(&s, 0, sizeof s);
		switch (ids[i]) {
		case 1:
			n = getu(&r);
			put(&s, r.p, r.end - r.p);
			put1(&s, 0x60); putu(&s, N);
			for (k = 0; k < N; k++)
				put1(&s, I64);
			put1(&s, 1); put1(&s, I64);
			for (k = 0; k < nhelpers; k++) {
				struct type *t = &types[helpers[k]];
				put1(&s, 0x60); putu(&s, t->np + 1); put(&s, t->params, t->np); put1(&s, I32);
				putu(&s, t->nr); put(&s, t->results, t->nr);
			}
			counted(out, 1, n + 1 + nhelpers, &s);
			break;
		case 3:
			n = getu(&r);
			put(&s, r.p, r.end - r.p);
			for (k = 0; k < nwrap; k++)
				putu(&s, common);
			for (k = 0; k < nparts; k++)
				putu(&s, functype[nimports + parts[k].func]);
			for (k = 0; k < nhelpers; k++)
				putu(&s, common + 1 + k);
			counted(out, 3, n + nwrap + nparts + nhelpers, &s);
			break;
		case 4:
			n = getu(&r);
			put(&s, r.p, r.end - r.p);
			put1(&s, 0x70); put1(&s, 1); putu(&s, nelems); putu(&s, nelems);
			counted(out, 4, n + 1, &s);
			tabledone = 1;
			break;
		case 9:
			n = getu(&r);
			put(&s, r.p, r.end - r.p);
			put1(&s, 2); putu(&s, table2);		/* active, for a table by number */
			put(&s, "\x41\x00\x0b\x00", 4);		/* i32.const 0, end; functions */
			putu(&s, nelems);
			for (k = 0; k < nelems; k++)
				putu(&s, firstwrap + wrap[elems[k]] - 1);
			counted(out, 9, n + 1, &s);
			break;
		case 10:
			counted(out, 10, nfuncs + nwrap + nparts + nhelpers, &code);
			break;
		default:
			put(&s, r.p, r.end - r.p);
			section(out, ids[i], NULL, &s);
		}
		free(s.p);
	}
	if (fclose(out))
		die("can't write %s", argv[2]);
	fprintf(stderr, "wasm-fpcast: %u calls of %u types, %u functions wrapped", ncalls, nhelpers, nwrap);
	fprintf(stderr, nparts ? ", big function in %u parts\n" : "\n", nparts);
	return 0;
}
