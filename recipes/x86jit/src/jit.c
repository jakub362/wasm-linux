/* Checks the instructions the Blink path JIT translates inline (register ALU, mov, lea, inc/dec, movsxd, jcc)
 * against a C model of the x86 flags. The model itself is validated by running this program natively:
 *   gcc -O1 -o x86jit jit.c && ./x86jit
 * Under Blink the same program checks the translation (compare BLINK_WASMJIT_INLINE=0 and =1). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;

static int fails, checks;
#define CF 1u
#define PF 4u
#define AF 16u
#define ZF 64u
#define SF 128u
#define OF 2048u
#define ALL (CF | PF | AF | ZF | SF | OF)

static u64 vals[] = {0, 1, 2, 3, 7, 8, 15, 16, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x7fffffffull,
	0x80000000ull, 0xffffffffull, 0x100000000ull, 0x7fffffffffffffffull, 0x8000000000000000ull,
	0xfffffffffffffffeull, 0xffffffffffffffffull, 0x123456789abcdef0ull, 0xfedcba9876543210ull,
	0x0f0f0f0f0f0f0f0full, 0x00000000ffffff00ull, 0x80000000ffffffffull};
#define NV (sizeof vals / sizeof vals[0])

static unsigned par(u64 z) { return !(__builtin_popcount(z & 0xff) & 1); }

/* kind: 0 add, 1 sub/cmp, 2 logic (z given in *z), 3 inc, 4 dec */
static unsigned model(int kind, int bits, u64 x, u64 y, u64 *z, unsigned oldf)
{
	u64 m = bits == 64 ? ~0ull : 0xffffffffull, r, cf = 0, of = 0, af = 0;
	int s = bits - 1;
	x &= m; y &= m;
	switch (kind) {
	case 0: r = (x + y) & m; cf = r < y; af = (r & 15) < (y & 15); of = ((r ^ x) & (r ^ y)) >> s & 1; break;
	case 1: r = (x - y) & m; cf = x < y; af = (x & 15) < (r & 15); of = ((x ^ y) & (r ^ x)) >> s & 1; break;
	case 2: r = *z & m; break;
	case 3: r = (x + 1) & m; cf = oldf & CF; of = ((r ^ x) & (r ^ 1)) >> s & 1; break;   /* Blink: af = 0 */
	default: r = (x - 1) & m; cf = oldf & CF; af = (x & 15) < (r & 15); of = ((r ^ x) & (x ^ 1)) >> s & 1; break;
	}
	*z = r;
	return (cf ? CF : 0) | (par(r) ? PF : 0) | (af ? AF : 0) | (r == 0 ? ZF : 0) | ((r >> s & 1) ? SF : 0) |
	       (of ? OF : 0);
}

static void bad(const char *what, u64 x, u64 y, u64 got, unsigned gf, u64 want, unsigned wf)
{
	if (fails++ < 25)
		printf("  FAIL %s x=%llx y=%llx: got %llx flags %x, want %llx flags %x\n", what,
		       (unsigned long long)x, (unsigned long long)y, (unsigned long long)got, gf,
		       (unsigned long long)want, wf);
}

/* ---- register/register and register/immediate ALU ---- */
#define RR(NAME, MN, X64, X32, Y64, Y32)                                                                       \
static u64 NAME##_64(u64 x, u64 y, u64 *f)                                                                     \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %2,%%" X64 "\n\t mov %3,%%" Y64 "\n\t " MN " %%" Y64 ",%%" X64                       \
		     "\n\t pushfq\n\t pop %1\n\t mov %%" X64 ",%0"                                             \
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(y) : X64, Y64, "cc");                                 \
	return r;                                                                                              \
}                                                                                                              \
static u64 NAME##_32(u64 x, u64 y, u64 *f)                                                                     \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %2,%%" X64 "\n\t mov %3,%%" Y64 "\n\t " MN " %%" Y32 ",%%" X32                       \
		     "\n\t pushfq\n\t pop %1\n\t mov %%" X64 ",%0"                                             \
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(y) : X64, Y64, "cc");                                 \
	return r;                                                                                              \
}
/* Gv,Ev direction (the register in the ModRM reg field is the destination) is the same text with the operands
 * swapped by the assembler choosing opcode 03/0B/..., so test both with an explicit .byte-free trick: */
#define RRF(NAME, MN, X64, X32, Y64, Y32)                                                                      \
static u64 NAME##_64(u64 x, u64 y, u64 *f)                                                                     \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %2,%%" X64 "\n\t mov %3,%%" Y64 "\n\t " MN " %%" Y64 ",%%" X64                       \
		     "\n\t pushfq\n\t pop %1\n\t mov %%" X64 ",%0"                                             \
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(y) : X64, Y64, "cc");                                 \
	return r;                                                                                              \
}

#define RRI(NAME, MN, IMM, X64, X32)                                                                           \
static u64 NAME##_64(u64 x, u64 y, u64 *f)                                                                     \
{                                                                                                              \
	u64 r; (void)y;                                                                                        \
	asm volatile("mov %2,%%" X64 "\n\t " MN " $" IMM ",%%" X64                                             \
		     "\n\t pushfq\n\t pop %1\n\t mov %%" X64 ",%0"                                             \
		     : "=&r"(r), "=&r"(*f) : "r"(x) : X64, "cc");                                              \
	return r;                                                                                              \
}                                                                                                              \
static u64 NAME##_32(u64 x, u64 y, u64 *f)                                                                     \
{                                                                                                              \
	u64 r; (void)y;                                                                                        \
	asm volatile("mov %2,%%" X64 "\n\t " MN " $" IMM ",%%" X32                                             \
		     "\n\t pushfq\n\t pop %1\n\t mov %%" X64 ",%0"                                             \
		     : "=&r"(r), "=&r"(*f) : "r"(x) : X64, "cc");                                              \
	return r;                                                                                              \
}

typedef u64 (*opf)(u64, u64, u64 *);

/* op: 0 add 1 or 2 and 3 sub 4 xor 5 cmp 6 test */
static void check(const char *name, opf f, int op, int bits, int useimm, u64 imm)
{
	u64 m = bits == 64 ? ~0ull : 0xffffffffull;
	unsigned mask = (op == 0 || op == 3 || op == 5) ? ALL : ALL & ~AF;
	for (unsigned i = 0; i < NV; i++)
	for (unsigned j = 0; j < (useimm ? 1u : NV); j++) {
		u64 x = vals[i], y = useimm ? imm : vals[j], fl, got, want, z;
		unsigned wf;
		got = f(x, y, &fl);
		switch (op) {
		case 0: wf = model(0, bits, x, y, &want, 0); break;
		case 3: wf = model(1, bits, x, y, &want, 0); break;
		case 5: wf = model(1, bits, x, y, &z, 0); want = x; break;
		default:
			z = op == 1 ? (x | y) : op == 4 ? (x ^ y) : (x & y);
			wf = model(2, bits, 0, 0, &z, 0);
			want = op == 6 ? x : z;
		}
		if (op != 5 && op != 6) want &= m;
		checks++;
		if (got != want || (fl & mask) != (wf & mask))
			bad(name, x, y, got, fl & mask, want, wf & mask);
	}
}

/* rax-immediate forms: the assembler picks 05/0D/25/2D/35/3D/A9 for these */
RR(add, "add", "rax", "eax", "rcx", "ecx")
RR(or, "or", "rax", "eax", "rcx", "ecx")
RR(and, "and", "rax", "eax", "rcx", "ecx")
RR(sub, "sub", "rax", "eax", "rcx", "ecx")
RR(xor, "xor", "rax", "eax", "rcx", "ecx")
RR(cmp, "cmp", "rax", "eax", "rcx", "ecx")
RR(test, "test", "rax", "eax", "rcx", "ecx")
RR(add9, "add", "r9", "r9d", "r10", "r10d")
RR(sub9, "sub", "r9", "r9d", "r10", "r10d")
RR(xor9, "xor", "r11", "r11d", "r8", "r8d")
RR(cmp9, "cmp", "r12", "r12d", "r15", "r15d")
RR(and9, "and", "rsi", "esi", "r13", "r13d")
RRI(addi8, "add", "-5", "rcx", "ecx")
RRI(addi32, "add", "0x12345678", "rdx", "edx")
RRI(subi8, "sub", "3", "rbx", "ebx")
RRI(subi32, "sub", "-0x1234567", "rdi", "edi")
RRI(andi8, "and", "-16", "rcx", "ecx")
RRI(andi32, "and", "0x7fff0000", "rdx", "edx")
RRI(ori32, "or", "-0x7fffffff", "r8", "r8d")
RRI(xori8, "xor", "-1", "rcx", "ecx")
RRI(cmpi8, "cmp", "100", "rdx", "edx")
RRI(cmpi32, "cmp", "-0x7fffff", "r9", "r9d")
RRI(testi32, "test", "-0x80000000", "rbp", "ebp")
RRI(addax, "add", "0x7ffffff0", "rax", "eax")
RRI(cmpax, "cmp", "0x1000", "rax", "eax")
RRI(testax, "test", "0x100", "rax", "eax")

#define RUN(NAME, OP) do { check(#NAME "_64", NAME##_64, OP, 64, 0, 0); check(#NAME "_32", NAME##_32, OP, 32, 0, 0); } while (0)
#define RUNI(NAME, OP, IMM) do { check(#NAME "_64", NAME##_64, OP, 64, 1, (u64)(int64_t)(IMM)); check(#NAME "_32", NAME##_32, OP, 32, 1, (u64)(int64_t)(IMM)); } while (0)

/* ---- inc/dec, mov, movsxd ---- */
static u64 inc64(u64 x, u64 cf, u64 *f)
{
	u64 r;
	asm volatile("mov %2,%%rax\n\t btr $0,%3\n\t mov %3,%%rcx\n\t shr $1,%%rcx\n\t" /* set CF from the low bit */
		     "mov %2,%%rax\n\t inc %%rax\n\t pushfq\n\t pop %1\n\t mov %%rax,%0"
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(cf) : "rax", "rcx", "cc");
	return r;
}
#define INCDEC(NAME, MN, W, X, SET)                                                                            \
static u64 NAME(u64 x, u64 cf, u64 *f)                                                                         \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %2,%%rax\n\t " SET "\n\t " MN " %%" X "\n\t pushfq\n\t pop %1\n\t mov %%rax,%0"      \
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(cf) : "rax", "rcx", "cc");                           \
	return r;                                                                                              \
}
/* cf: 0 clear, 1 set before the instruction (stc/clc) */
#define SETCF "test %3,%3\n\t jz 1f\n\t stc\n\t jmp 2f\n1:\n\t clc\n2:\n\t"
INCDEC(inc_64, "inc", 64, "rax", SETCF)
INCDEC(inc_32, "inc", 32, "eax", SETCF)
INCDEC(dec_64, "dec", 64, "rax", SETCF)
INCDEC(dec_32, "dec", 32, "eax", SETCF)

static void check_incdec(const char *name, opf f, int dec, int bits)
{
	u64 m = bits == 64 ? ~0ull : 0xffffffffull;
	for (unsigned i = 0; i < NV; i++)
	for (unsigned c = 0; c < 2; c++) {
		u64 x = vals[i], fl, z, got = f(x, c, &fl);
		unsigned wf = model(dec ? 4 : 3, bits, x, 0, &z, c ? CF : 0), mask = ALL & ~AF;
		checks++;
		if (got != (z & m) || (fl & mask) != (wf & mask))
			bad(name, x, c, got, fl & mask, z & m, wf & mask);
	}
}

#define MOV(NAME, BODY)                                                                                        \
static u64 NAME(u64 x, u64 y, u64 *f)                                                                          \
{                                                                                                              \
	u64 r; (void)f; (void)y;                                                                               \
	asm volatile("mov %1,%%rcx\n\t mov $0x5555555555555555,%%rax\n\t mov $0x3333333333333333,%%rdx\n\t "  \
		     BODY "\n\t mov %%rax,%0"                                                                  \
		     : "=&r"(r) : "r"(x) : "rax", "rcx", "rdx", "r8", "r9", "cc");                             \
	return r;                                                                                              \
}
MOV(mov_rr64, "mov %%rcx,%%rax")
MOV(mov_rr32, "mov %%ecx,%%eax")
MOV(mov_rl64, "mov %%rcx,%%r8\n\t mov %%r8,%%rax")
MOV(mov_i64, "mov $0x123456789abcdef0,%%rax")
MOV(mov_i32, "mov $0x80000001,%%eax")
MOV(mov_c7_64, "movq $-5,%%rax")
MOV(mov_c7_32, "movl $-5,%%eax")
MOV(mov_c7_r9, "movq $0x7fffffff,%%r9\n\t mov %%r9,%%rax")
MOV(movsxd, "movslq %%ecx,%%rax")
MOV(movsxd9, "mov %%rcx,%%r9\n\t movslq %%r9d,%%rax")
MOV(nop_mov, "nop\n\t nop\n\t mov %%rcx,%%rax\n\t nop")

static u64 mov_expect(const char *n, u64 x)
{
	if (!strcmp(n, "mov_rr64") || !strcmp(n, "mov_rl64")) return x;
	if (!strcmp(n, "mov_rr32")) return x & 0xffffffffull;
	if (!strcmp(n, "mov_i64")) return 0x123456789abcdef0ull;
	if (!strcmp(n, "mov_i32")) return 0x80000001ull;
	if (!strcmp(n, "mov_c7_64")) return (u64)-5;
	if (!strcmp(n, "mov_c7_32")) return 0xfffffffbull;
	if (!strcmp(n, "mov_c7_r9")) return 0x7fffffffull;
	if (!strcmp(n, "movsxd") || !strcmp(n, "movsxd9")) return (u64)(int64_t)(int32_t)x;
	return x;
}
static void check_mov(const char *n, opf f)
{
	for (unsigned i = 0; i < NV; i++) {
		u64 fl, got = f(vals[i], 0, &fl), want = mov_expect(n, vals[i]);
		checks++;
		if (got != want) bad(n, vals[i], 0, got, 0, want, 0);
	}
}

/* ---- lea ---- */
static char sink[8];
#define LEA(NAME, BODY, EXPR)                                                                                  \
static u64 NAME(u64 a, u64 b)                                                                                  \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %1,%%rax\n\t mov %2,%%rcx\n\t mov %1,%%r9\n\t mov %2,%%r10\n\t mov $0x7777,%%rdx\n\t " BODY \
		     "\n\t mov %%rdx,%0"                                                                       \
		     : "=&r"(r) : "r"(a), "r"(b), "m"(sink) : "rax", "rcx", "rdx", "r9", "r10", "r11", "cc");  \
	return r;                                                                                              \
}                                                                                                              \
static u64 NAME##_want(u64 a, u64 b) { (void)a; (void)b; return EXPR; }
LEA(lea1, "lea 0x10(%%rax),%%rdx", a + 0x10)
LEA(lea2, "lea (%%rax,%%rcx,4),%%rdx", a + b * 4)
LEA(lea3, "lea 8(%%rax,%%rcx,8),%%rdx", a + b * 8 + 8)
LEA(lea4, "lea 0x12345(,%%rcx,2),%%rdx", b * 2 + 0x12345)
LEA(lea5, "lea 8(%%r9,%%r10,2),%%r11\n\t mov %%r11,%%rdx", a + b * 2 + 8)
LEA(lea6, "lea -1(%%rax,%%rcx),%%edx", (a + b - 1) & 0xffffffffull)
LEA(lea7, "lea 0x10(%%rax),%%edx", (a + 0x10) & 0xffffffffull)
LEA(lea8, "lea (%%rax),%%rdx", a)
LEA(lea9, "lea -0x80(%%rax),%%rdx", a - 0x80)
LEA(lea10, "lea 0x1234567(%%rax,%%rcx,1),%%rdx", a + b + 0x1234567)
LEA(lea11, "lea (%%rax,%%rax,2),%%rdx", a * 3)
LEA(lea12, "lea sink(%%rip),%%rdx", (u64)sink)
LEA(lea13, "lea sink+3(%%rip),%%rdx", (u64)sink + 3)
LEA(lea14, "lea (%%r9),%%r11\n\t mov %%r11,%%rdx", a)
#define CLEA(N) do { for (unsigned i = 0; i < NV; i++) for (unsigned j = 0; j < 4; j++) { \
	u64 a = vals[i], b = vals[(i * 7 + j * 3) % NV], got = N(a, b), want = N##_want(a, b); checks++; \
	if (got != want) bad(#N, a, b, got, 0, want, 0); } } while (0)

/* ---- conditional jumps: cmp / add / test, then every condition ---- */
static int cond(int cc, unsigned f)
{
	unsigned c = f & CF, z = (f & ZF) != 0, s = (f & SF) != 0, o = (f & OF) != 0, p = (f & PF) != 0;
	int r;
	switch (cc >> 1) {
	case 0: r = o; break;
	case 1: r = c; break;
	case 2: r = z; break;
	case 3: r = c | z; break;
	case 4: r = s; break;
	case 5: r = p; break;
	case 6: r = s != o; break;
	default: r = (s != o) | z; break;
	}
	return (cc & 1) ? !r : r;
}
#define JCC(N, CC, FLAGSOP)                                                                                    \
static u64 jcc_##N(u64 x, u64 y, u64 *f)                                                                       \
{                                                                                                              \
	u64 r;                                                                                                 \
	asm volatile("mov %2,%%rax\n\t mov %3,%%rcx\n\t " FLAGSOP "\n\t pushfq\n\t pop %1\n\t"                \
		     "mov $0,%%rdx\n\t j" CC " 1f\n\t jmp 2f\n1:\n\t mov $1,%%rdx\n2:\n\t mov %%rdx,%0"        \
		     : "=&r"(r), "=&r"(*f) : "r"(x), "r"(y) : "rax", "rcx", "rdx", "cc");                      \
	return r;                                                                                              \
}
JCC(o, "o", "cmp %%rcx,%%rax") JCC(no, "no", "cmp %%rcx,%%rax") JCC(b, "b", "cmp %%rcx,%%rax")
JCC(ae, "ae", "cmp %%rcx,%%rax") JCC(e, "e", "cmp %%rcx,%%rax") JCC(ne, "ne", "cmp %%rcx,%%rax")
JCC(be, "be", "cmp %%rcx,%%rax") JCC(a, "a", "cmp %%rcx,%%rax") JCC(s, "s", "cmp %%rcx,%%rax")
JCC(ns, "ns", "cmp %%rcx,%%rax") JCC(l, "l", "cmp %%rcx,%%rax") JCC(ge, "ge", "cmp %%rcx,%%rax")
JCC(le, "le", "cmp %%rcx,%%rax") JCC(g, "g", "cmp %%rcx,%%rax")
JCC(p, "p", "add %%rcx,%%rax") JCC(np, "np", "add %%rcx,%%rax")
JCC(p32, "p", "xor %%ecx,%%eax") JCC(np32, "np", "test %%ecx,%%eax")
JCC(l32, "l", "cmp %%ecx,%%eax") JCC(a32, "a", "add %%ecx,%%eax") JCC(o32, "o", "add %%ecx,%%eax")
#define CJ(N, CCN, BITS, KIND) do { for (unsigned i = 0; i < NV; i++) for (unsigned j = 0; j < NV; j++) { \
	u64 x = vals[i], y = vals[j], fl, z = 0, got = jcc_##N(x, y, &fl); unsigned wf; \
	if (KIND == 1) wf = model(1, BITS, x, y, &z, 0); else if (KIND == 0) wf = model(0, BITS, x, y, &z, 0); \
	else { z = KIND == 2 ? (x ^ y) : (x & y); wf = model(2, BITS, 0, 0, &z, 0); } \
	checks++; if (got != (u64)cond(CCN, wf)) bad("jcc_" #N, x, y, got, fl & ALL, cond(CCN, wf), wf); } } while (0)


/* ---- memory operands: each memory form is compared with the equivalent load / register op / store sequence ---- */
static unsigned char pg[3 * 4096 + 64] __attribute__((aligned(4096)));
static unsigned char ref[128], after1[32];
static u64 offs[] = {0, 8, 100, 4080, 4084, 4088, 4089, 4092, 4093, 4095, 4096, 4097, 4100, 8180, 8185, 8191};
#define NO (sizeof offs / sizeof offs[0])

static void fillpg(void)
{
	u64 x = 0x9e3779b97f4a7c15ull;
	for (unsigned i = 0; i < sizeof pg; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; pg[i] = (unsigned char)x; }
}
static void bad_mem(const char *w, u64 off, u64 x, u64 got, u64 want)
{
	if (fails++ < 25) printf("  FAIL %s off=%llu x=%llx: got %llx want %llx\n", w, (unsigned long long)off,
				 (unsigned long long)x, (unsigned long long)got, (unsigned long long)want);
}
/* MEMOP: rax = x, rdi = address of the memory operand; leaves rax, flags, and 8 bytes at (rdi) to compare.
 * The reference copy sits at ref[] (always the same page), the tested one at pg+off. */
#define MEMOP(NAME, MEMI, REFI, FM)                                                                            \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 3; rep++)                                                                 \
	for (unsigned i = 0; i < NO; i++)                                                                      \
	for (unsigned j = 0; j < NV; j++) {                                                                    \
		u64 off = offs[i], x = vals[j], r1, r2, f1, f2, m1 = 0;                                        \
		unsigned char *p = pg + off;                                                                   \
		memcpy(ref, p, 32);                                                                            \
		asm volatile("mov %2,%%rdi\n\t mov %3,%%rax\n\t " MEMI "\n\t pushfq\n\t pop %1\n\t mov %%rax,%0" \
			     : "=&r"(r1), "=&r"(f1) : "r"(p), "r"(x)  \
			     : "rax", "rcx", "rdx", "rdi", "cc", "memory");                                    \
		memcpy(after1, p, 32);                                                                         \
		memcpy(p, ref, 32);                                                                            \
		memcpy(ref + 64, ref, 32);                                                                     \
		asm volatile("mov %2,%%rdi\n\t mov %3,%%rax\n\t " REFI "\n\t pushfq\n\t pop %1\n\t mov %%rax,%0" \
			     : "=&r"(r2), "=&r"(f2) : "r"(ref + 64), "r"(x) \
			     : "rax", "rcx", "rdx", "rdi", "cc", "memory");                                    \
		m1 = memcmp(after1, ref + 64, 32) != 0;                                                        \
		checks++;                                                                                      \
		if (r1 != r2) bad_mem(#NAME " rax", off, x, r1, r2);                                           \
		else if (m1) bad_mem(#NAME " mem", off, x, *(u64 *)after1, *(u64 *)(ref + 64));                                      \
		else if (((f1 ^ f2) & (FM)) != 0) bad_mem(#NAME " flags", off, x, f1 & (FM), f2 & (FM));       \
	}                                                                                                      \
}
#define NOAF (ALL & ~AF)
MEMOP(m_ld64, "mov (%%rdi),%%rax", "mov (%%rdi),%%rax", 0)
MEMOP(m_ld32, "mov (%%rdi),%%eax", "mov (%%rdi),%%eax", 0)
MEMOP(m_ld64d, "mov 8(%%rdi),%%rax", "mov 8(%%rdi),%%rax", 0)
MEMOP(m_ldidx, "mov $3,%%rcx\n\t mov -8(%%rdi,%%rcx,4),%%eax", "mov $3,%%rcx\n\t mov -8(%%rdi,%%rcx,4),%%eax", 0)
MEMOP(m_st64, "mov %%rax,(%%rdi)", "mov %%rax,(%%rdi)", 0)
MEMOP(m_st32, "mov %%eax,4(%%rdi)", "mov %%eax,4(%%rdi)", 0)
MEMOP(m_sti64, "movq $-7,(%%rdi)", "movq $-7,(%%rdi)", 0)
MEMOP(m_sti32, "movl $0x12345678,(%%rdi)", "movl $0x12345678,(%%rdi)", 0)
MEMOP(m_add_rm, "add (%%rdi),%%rax", "mov (%%rdi),%%rcx\n\t add %%rcx,%%rax", ALL)
MEMOP(m_add32_rm, "add (%%rdi),%%eax", "mov (%%rdi),%%ecx\n\t add %%ecx,%%eax", ALL)
MEMOP(m_sub_rm, "sub (%%rdi),%%rax", "mov (%%rdi),%%rcx\n\t sub %%rcx,%%rax", ALL)
MEMOP(m_cmp_rm, "cmp (%%rdi),%%rax", "mov (%%rdi),%%rcx\n\t cmp %%rcx,%%rax", ALL)
MEMOP(m_and_rm, "and (%%rdi),%%eax", "mov (%%rdi),%%ecx\n\t and %%ecx,%%eax", NOAF)
MEMOP(m_xor_rm, "xor 8(%%rdi),%%rax", "mov 8(%%rdi),%%rcx\n\t xor %%rcx,%%rax", NOAF)
MEMOP(m_or_rm, "or (%%rdi),%%rax", "mov (%%rdi),%%rcx\n\t or %%rcx,%%rax", NOAF)
MEMOP(m_add_mr, "add %%rax,(%%rdi)", "mov (%%rdi),%%rcx\n\t add %%rax,%%rcx\n\t mov %%rcx,(%%rdi)", ALL)
MEMOP(m_add32_mr, "add %%eax,(%%rdi)", "mov (%%rdi),%%ecx\n\t add %%eax,%%ecx\n\t mov %%ecx,(%%rdi)", ALL)
MEMOP(m_sub_mr, "sub %%rax,(%%rdi)", "mov (%%rdi),%%rcx\n\t sub %%rax,%%rcx\n\t mov %%rcx,(%%rdi)", ALL)
MEMOP(m_cmp_mr, "cmp %%rax,(%%rdi)", "mov (%%rdi),%%rcx\n\t cmp %%rax,%%rcx", ALL)
MEMOP(m_cmp32_mr, "cmp %%eax,(%%rdi)", "mov (%%rdi),%%ecx\n\t cmp %%eax,%%ecx", ALL)
MEMOP(m_and_mr, "and %%eax,(%%rdi)", "mov (%%rdi),%%ecx\n\t and %%eax,%%ecx\n\t mov %%ecx,(%%rdi)", NOAF)
MEMOP(m_xor_mr, "xor %%rax,(%%rdi)", "mov (%%rdi),%%rcx\n\t xor %%rax,%%rcx\n\t mov %%rcx,(%%rdi)", NOAF)
MEMOP(m_or_mr, "or %%eax,(%%rdi)", "mov (%%rdi),%%ecx\n\t or %%eax,%%ecx\n\t mov %%ecx,(%%rdi)", NOAF)
MEMOP(m_addi8, "addq $-3,(%%rdi)", "mov (%%rdi),%%rcx\n\t add $-3,%%rcx\n\t mov %%rcx,(%%rdi)", ALL)
MEMOP(m_addi32, "addl $0x12345678,(%%rdi)", "mov (%%rdi),%%ecx\n\t add $0x12345678,%%ecx\n\t mov %%ecx,(%%rdi)", ALL)
MEMOP(m_cmpi8, "cmpq $5,(%%rdi)", "mov (%%rdi),%%rcx\n\t cmp $5,%%rcx", ALL)
MEMOP(m_cmpi32, "cmpl $-0x1234567,(%%rdi)", "mov (%%rdi),%%ecx\n\t cmp $-0x1234567,%%ecx", ALL)
MEMOP(m_subi8, "subl $100,(%%rdi)", "mov (%%rdi),%%ecx\n\t sub $100,%%ecx\n\t mov %%ecx,(%%rdi)", ALL)
MEMOP(m_andi32, "andq $0x7fff0000,(%%rdi)", "mov (%%rdi),%%rcx\n\t and $0x7fff0000,%%rcx\n\t mov %%rcx,(%%rdi)", NOAF)
MEMOP(m_test_mr, "test %%rax,(%%rdi)", "mov (%%rdi),%%rcx\n\t test %%rax,%%rcx", NOAF)
MEMOP(m_test32_mr, "test %%eax,(%%rdi)", "mov (%%rdi),%%ecx\n\t test %%eax,%%ecx", NOAF)
MEMOP(m_testi32, "testl $0x80000000,(%%rdi)", "mov (%%rdi),%%ecx\n\t test $0x80000000,%%ecx", NOAF)
MEMOP(m_testi64, "testq $0xff,(%%rdi)", "mov (%%rdi),%%rcx\n\t test $0xff,%%rcx", NOAF)

MEMOP(m_r9, "mov %%rdi,%%r9\n\t mov 4(%%r9),%%r10\n\t mov %%r10,%%rax", "mov 4(%%rdi),%%rax", 0)
MEMOP(m_sib, "mov %%rdi,%%rdx\n\t mov $2,%%rcx\n\t add 6(%%rdx,%%rcx,8),%%rax", "mov 22(%%rdi),%%rcx\n\t add %%rcx,%%rax", ALL)
MEMOP(m_movzxb, "movzbl (%%rdi),%%eax", "mov (%%rdi),%%eax\n\t and $0xff,%%eax", 0)
MEMOP(m_movzxw64, "movzwq (%%rdi),%%rax", "mov (%%rdi),%%rax\n\t and $0xffff,%%rax", 0)
MEMOP(m_movsxb32, "movsbl (%%rdi),%%eax", "movsbl (%%rdi),%%eax", 0)
MEMOP(m_movsxb64, "movsbq 1(%%rdi),%%rax", "movsbq 1(%%rdi),%%rax", 0)
MEMOP(m_movsxw32, "movswl (%%rdi),%%eax", "movswl (%%rdi),%%eax", 0)
MEMOP(m_movsxw64, "movswq (%%rdi),%%rax", "movswq (%%rdi),%%rax", 0)

/* ---- shifts by an immediate, movzx / movsx ---- */
#define SHIFT(NAME, INSN, KIND, N, BITS)                                                                       \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 3; rep++)                                                                 \
	for (unsigned j = 0; j < NV; j++) {                                                                    \
		u64 x = vals[j], got, fl, mk = BITS == 64 ? ~0ull : 0xffffffffull, xm = x & mk, z, cf;         \
		int64_t sx = BITS == 64 ? (int64_t)x : (int64_t)(int32_t)x;                                    \
		unsigned want;                                                                                 \
		asm volatile("mov %2,%%rax\n\t " INSN "\n\t pushfq\n\t pop %1\n\t mov %%rax,%0"                \
			     : "=&r"(got), "=&r"(fl) : "r"(x) : "rax", "cc");                                  \
		if (KIND == 0) { z = (xm << N) & mk; cf = (xm >> (BITS - N)) & 1; }                            \
		else if (KIND == 1) { z = xm >> N; cf = (xm >> (N - 1)) & 1; }                                 \
		else { z = (u64)(sx >> N) & mk; cf = (u64)(sx >> (N - 1)) & 1; }                               \
		want = (unsigned)cf | par(z) * PF | (z == 0) * ZF | (unsigned)((z >> (BITS - 1)) & 1) * SF;    \
		checks++;                                                                                      \
		if (got != z) bad_mem(#NAME " result", N, x, got, z);                                          \
		else if (((fl ^ want) & (CF | PF | ZF | SF)) != 0) bad_mem(#NAME " flags", N, x, fl & ALL, want); \
		else if (N == 1 && KIND != 2) {                                                                \
			unsigned of = KIND == 0 ? (unsigned)(((z >> (BITS - 1)) & 1) ^ cf)                     \
					       : (unsigned)(((xm >> (BITS - 1)) & 1));                         \
			if (((fl >> 11) & 1) != of) bad_mem(#NAME " of", N, x, (fl >> 11) & 1, of);            \
		}                                                                                              \
	}                                                                                                      \
}
SHIFT(shl64_1, "shl $1,%%rax", 0, 1, 64) SHIFT(shl64_5, "shl $5,%%rax", 0, 5, 64) SHIFT(shl64_63, "shl $63,%%rax", 0, 63, 64)
SHIFT(shl32_1, "shl $1,%%eax", 0, 1, 32) SHIFT(shl32_7, "shl $7,%%eax", 0, 7, 32) SHIFT(shl32_31, "shl $31,%%eax", 0, 31, 32)
SHIFT(shr64_1, "shr $1,%%rax", 1, 1, 64) SHIFT(shr64_9, "shr $9,%%rax", 1, 9, 64) SHIFT(shr64_63, "shr $63,%%rax", 1, 63, 64)
SHIFT(shr32_1, "shr $1,%%eax", 1, 1, 32) SHIFT(shr32_4, "shr $4,%%eax", 1, 4, 32) SHIFT(shr32_31, "shr $31,%%eax", 1, 31, 32)
SHIFT(sar64_1, "sar $1,%%rax", 2, 1, 64) SHIFT(sar64_12, "sar $12,%%rax", 2, 12, 64) SHIFT(sar64_63, "sar $63,%%rax", 2, 63, 64)
SHIFT(sar32_1, "sar $1,%%eax", 2, 1, 32) SHIFT(sar32_3, "sar $3,%%eax", 2, 3, 32) SHIFT(sar32_31, "sar $31,%%eax", 2, 31, 32)

#define MOVX(NAME, INSN, EXPR)                                                                                 \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 3; rep++)                                                                 \
	for (unsigned j = 0; j < NV; j++) {                                                                    \
		u64 x = vals[j], got, want = (EXPR);                                                           \
		asm volatile("mov %1,%%rcx\n\t mov %1,%%rsi\n\t mov $0x5555555555555555,%%rax\n\t " INSN "\n\t mov %%rax,%0" \
			     : "=&r"(got) : "r"(x) : "rax", "rcx", "rsi", "rdx", "cc");                        \
		checks++;                                                                                      \
		if (got != want) bad_mem(#NAME, 0, x, got, want);                                              \
	}                                                                                                      \
}
MOVX(movzx_b32, "movzbl %%cl,%%eax", x & 0xff)
MOVX(movzx_b64, "movzbq %%cl,%%rax", x & 0xff)
MOVX(movzx_w32, "movzwl %%cx,%%eax", x & 0xffff)
MOVX(movzx_w64, "movzwq %%cx,%%rax", x & 0xffff)
MOVX(movsx_b32, "movsbl %%cl,%%eax", (u64)(uint32_t)(int32_t)(int8_t)x)
MOVX(movsx_b64, "movsbq %%cl,%%rax", (u64)(int64_t)(int8_t)x)
MOVX(movsx_w32, "movswl %%cx,%%eax", (u64)(uint32_t)(int32_t)(int16_t)x)
MOVX(movsx_w64, "movswq %%cx,%%rax", (u64)(int64_t)(int16_t)x)
MOVX(movzx_sil, "movzbl %%sil,%%eax", x & 0xff)

/* the stack: -mno-red-zone is required (push/pop below rsp) */
static u64 stk_push_pop(u64 x)
{
	u64 r;
	asm volatile("mov %1,%%rax\n\t push %%rax\n\t push $-5\n\t push $0x12345\n\t pop %%rcx\n\t pop %%rdx\n\t pop %%r8\n\t"
		     "add %%rcx,%%rdx\n\t add %%rdx,%%r8\n\t mov %%r8,%0"
		     : "=&r"(r) : "r"(x) : "rax", "rcx", "rdx", "r8", "cc", "memory");
	return r;
}
static u64 stk_rsp(u64 x)
{
	u64 r;  /* push rsp stores the old rsp; pop rsp loads rsp from the stack */
	asm volatile("mov %%rsp,%%rdx\n\t push %%rsp\n\t pop %%rax\n\t sub %%rdx,%%rax\n\t mov %%rax,%0\n\t"
		     "push %%rdx\n\t pop %%rsp\n\t mov %%rsp,%%rcx\n\t cmp %%rcx,%%rdx\n\t sete %%al\n\t movzbl %%al,%%eax\n\t add %%rax,%0"
		     : "=&r"(r) : "r"(x) : "rax", "rcx", "rdx", "cc", "memory");
	(void)x;
	return r;
}
static u64 stk_call(u64 x)
{
	u64 r;
	asm volatile("mov %1,%%rax\n\t call 1f\n\t add $7,%%rax\n\t jmp 2f\n"
		     "1:\n\t add $100,%%rax\n\t call 3f\n\t ret\n"
		     "3:\n\t add $1000,%%rax\n\t ret\n"
		     "2:\n\t mov %%rax,%0"
		     : "=&r"(r) : "r"(x) : "rax", "cc", "memory");
	return r;
}
static u64 stk_callr(u64 x)
{
	u64 r;
	asm volatile("mov %1,%%rax\n\t lea 1f(%%rip),%%rcx\n\t call *%%rcx\n\t add $7,%%rax\n\t jmp 2f\n"
		     "1:\n\t add $100,%%rax\n\t ret\n"
		     "2:\n\t lea 3f(%%rip),%%rdx\n\t jmp *%%rdx\n\t mov $0,%%rax\n"
		     "3:\n\t mov %%rax,%0"
		     : "=&r"(r) : "r"(x) : "rax", "rcx", "rdx", "cc", "memory");
	return r;
}
static u64 stk_pushret(u64 x)
{
	u64 r;  /* ret to an address that was pushed */
	asm volatile("mov %1,%%rax\n\t lea 1f(%%rip),%%rcx\n\t push %%rcx\n\t ret\n\t mov $0,%%rax\n"
		     "1:\n\t add $9,%%rax\n\t mov %%rax,%0"
		     : "=&r"(r) : "r"(x) : "rax", "rcx", "cc", "memory");
	return r;
}
static void check_stack(void)
{
	for (unsigned rep = 0; rep < 5; rep++)
	for (unsigned i = 0; i < NV; i++) {
		u64 x = vals[i], got, want;
		got = stk_push_pop(x); want = x + (u64)-5 + 0x12345; checks++;
		if (got != want) bad_mem("push_pop", 0, x, got, want);
		got = stk_rsp(x); want = 1; checks++;
		if (got != want) bad_mem("push_pop_rsp", 0, x, got, want);
		got = stk_call(x); want = x + 1107; checks++;
		if (got != want) bad_mem("call_ret", 0, x, got, want);
		got = stk_callr(x); want = x + 107; checks++;
		if (got != want) bad_mem("call_reg_jmp_reg", 0, x, got, want);
		got = stk_pushret(x); want = x + 9; checks++;
		if (got != want) bad_mem("push_ret", 0, x, got, want);
	}
}
#define RUNM(N) N()


/* ---- cmovcc / setcc on registers: flags from cmp a,b, expected value computed in C ---- */
static int cc_true(int cc, u64 a, u64 b)
{
	u64 d = a - b;
	int cf = a < b, zf = d == 0, sf = (int)(d >> 63), of = (int)(((a ^ b) & (a ^ d)) >> 63), pf = par(d);
	int r;
	switch (cc >> 1) {
	case 0: r = of; break;
	case 1: r = cf; break;
	case 2: r = zf; break;
	case 3: r = cf | zf; break;
	case 4: r = sf; break;
	case 5: r = pf; break;
	case 6: r = sf != of; break;
	default: r = zf | (sf != of); break;
	}
	return (cc & 1) ? !r : r;
}
#define CMOVT(NAME, CC, IDX)                                                                                   \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned i = 0; i < NV; i++)                                                                      \
	for (unsigned j = 0; j < NV; j++) {                                                                    \
		u64 a = vals[i], b = vals[j], g64, g32, gs, e64, e32, es;                                      \
		asm volatile("mov $0x1122334455667788,%%rax\n\t mov $0xa5a5a5a5c3c3c3c3,%%rdx\n\t"            \
			     "mov $0xdeadbeefcafe0f00,%%r8\n\t cmp %3,%2\n\t cmov" CC " %%rdx,%%rax\n\t"       \
			     "mov %%rax,%0\n\t mov $0x1122334455667788,%%rax\n\t cmp %3,%2\n\t"                \
			     "cmov" CC " %%edx,%%eax\n\t mov %%rax,%1\n\t cmp %3,%2\n\t set" CC " %%r8b\n\t"   \
			     "mov %%r8,%4"                                                                     \
			     : "=&r"(g64), "=&r"(g32), "+r"(a), "+r"(b), "=&r"(gs) : : "rax", "rdx", "r8", "cc");  \
		a = vals[i], b = vals[j];                                                                      \
		e64 = cc_true(IDX, a, b) ? 0xa5a5a5a5c3c3c3c3ull : 0x1122334455667788ull;                      \
		e32 = cc_true(IDX, a, b) ? 0xc3c3c3c3ull : 0x55667788ull;                                      \
		es = 0xdeadbeefcafe0f00ull | (u64)cc_true(IDX, a, b);                                          \
		checks += 3;                                                                                   \
		if (g64 != e64) bad_mem(#NAME " cmov64", IDX, a, g64, e64);                                    \
		if (g32 != e32) bad_mem(#NAME " cmov32", IDX, a, g32, e32);                                    \
		if (gs != es) bad_mem(#NAME " setcc", IDX, a, gs, es);                                         \
	}                                                                                                      \
}
CMOVT(cm_o, "o", 0) CMOVT(cm_no, "no", 1) CMOVT(cm_b, "b", 2) CMOVT(cm_ae, "ae", 3) CMOVT(cm_e, "e", 4) CMOVT(cm_ne, "ne", 5)
CMOVT(cm_be, "be", 6) CMOVT(cm_a, "a", 7) CMOVT(cm_s, "s", 8) CMOVT(cm_ns, "ns", 9) CMOVT(cm_p, "p", 10) CMOVT(cm_np, "np", 11)
CMOVT(cm_l, "l", 12) CMOVT(cm_ge, "ge", 13) CMOVT(cm_le, "le", 14) CMOVT(cm_g, "g", 15)


/* ---- SSE2: 128-bit moves and bit/byte operations; expected values are computed in C ---- */
static void sse_ref(int k, const unsigned char *a, const unsigned char *m, unsigned char *out)
{
	for (int i = 0; i < 16; i++) {
		unsigned char r;
		switch (k) {
		case 0: r = m[i]; break;
		case 1: r = a[i] ^ m[i]; break;
		case 2: r = a[i] & m[i]; break;
		case 3: r = a[i] | m[i]; break;
		case 4: r = ~a[i] & m[i]; break;
		case 5: r = a[i] == m[i] ? 0xff : 0; break;
		case 8: r = a[i] < m[i] ? a[i] : m[i]; break;
		default: r = 0; break;
		}
		out[i] = r;
	}
	if (k == 6 || k == 7) {
		int w = k == 6 ? 2 : 4;
		for (int i = 0; i < 16; i += w) {
			int eq = memcmp(a + i, m + i, w) == 0;
			for (int j = 0; j < w; j++) out[i + j] = eq ? 0xff : 0;
		}
	}
}
static u64 sse_seed = 88172645463325252ull;
static void sse_fill(unsigned char *a, unsigned char *m)
{
	for (int i = 0; i < 16; i++) {
		sse_seed ^= sse_seed << 13; sse_seed ^= sse_seed >> 7; sse_seed ^= sse_seed << 17;
		a[i] = (unsigned char)sse_seed;
		m[i] = (sse_seed >> 40) & 1 ? a[i] : (unsigned char)(sse_seed >> 16);
		if ((sse_seed >> 50) & 3) m[i] = a[i] ^ (unsigned char)((sse_seed >> 56) & 1);
	}
}
#define SSEL(NAME, INSN, K, ALIGN)                                                                             \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 4; rep++)                                                                 \
	for (unsigned i = 0; i < NO; i++) {                                                                    \
		u64 off = offs[i];                                                                             \
		unsigned char a[16], m[16], out[16], want[16], *p = pg + off;                                  \
		if ((ALIGN) && (off & 15)) continue;                                                           \
		sse_fill(a, m);                                                                                \
		memcpy(p, m, 16);                                                                              \
		asm volatile("mov %0,%%rdi\n\t movdqu (%1),%%xmm0\n\t " INSN "\n\t movdqu %%xmm0,(%2)"         \
			     : : "r"(p), "r"(a), "r"(out) : "rdi", "xmm0", "memory");                          \
		sse_ref(K, a, m, want);                                                                        \
		checks++;                                                                                      \
		if (memcmp(out, want, 16)) bad_mem(#NAME " xmm0", off, *(u64 *)a, *(u64 *)out, *(u64 *)want);  \
		else if (memcmp(p, m, 16)) bad_mem(#NAME " mem", off, *(u64 *)m, *(u64 *)p, *(u64 *)m);        \
	}                                                                                                      \
}
#define SSES(NAME, INSN, ALIGN)                                                                                \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 4; rep++)                                                                 \
	for (unsigned i = 0; i < NO; i++) {                                                                    \
		u64 off = offs[i];                                                                             \
		unsigned char a[16], m[16], *p = pg + off, before[48], want[48];                               \
		if ((ALIGN) && (off & 15)) continue;                                                           \
		sse_fill(a, m);                                                                                \
		memcpy(p, m, 16);                                                                              \
		memcpy(before, p - 16, 48);                                                                    \
		memcpy(want, before, 48); memcpy(want + 16, a, 16);                                            \
		asm volatile("mov %0,%%rdi\n\t movdqu (%1),%%xmm0\n\t " INSN : : "r"(p), "r"(a)               \
			     : "rdi", "xmm0", "memory");                                                       \
		checks++;                                                                                      \
		if (memcmp(p - 16, want, 48)) bad_mem(#NAME " mem", off, *(u64 *)a, *(u64 *)p, *(u64 *)a);    \
	}                                                                                                      \
}
#define SSER(NAME, INSN, K)                                                                                    \
static void NAME(void)                                                                                         \
{                                                                                                              \
	for (unsigned rep = 0; rep < 40; rep++) {                                                              \
		unsigned char a[16], m[16], out[16], want[16];                                                 \
		sse_fill(a, m);                                                                                \
		asm volatile("movdqu (%0),%%xmm0\n\t movdqu (%1),%%xmm1\n\t " INSN "\n\t movdqu %%xmm0,(%2)"   \
			     : : "r"(a), "r"(m), "r"(out) : "xmm0", "xmm1", "memory");                         \
		sse_ref(K, a, m, want);                                                                        \
		checks++;                                                                                      \
		if (memcmp(out, want, 16)) bad_mem(#NAME, 0, *(u64 *)a, *(u64 *)out, *(u64 *)want);           \
	}                                                                                                      \
}
SSEL(sse_ldu, "movdqu (%%rdi),%%xmm0", 0, 0) SSEL(sse_ldups, "movups (%%rdi),%%xmm0", 0, 0)
SSEL(sse_lda, "movdqa (%%rdi),%%xmm0", 0, 1) SSEL(sse_ldaps, "movaps (%%rdi),%%xmm0", 0, 1)
SSEL(sse_pxor, "pxor (%%rdi),%%xmm0", 1, 1) SSEL(sse_pand, "pand (%%rdi),%%xmm0", 2, 1)
SSEL(sse_por, "por (%%rdi),%%xmm0", 3, 1) SSEL(sse_pandn, "pandn (%%rdi),%%xmm0", 4, 1)
SSEL(sse_pcmpb, "pcmpeqb (%%rdi),%%xmm0", 5, 1) SSEL(sse_pcmpw, "pcmpeqw (%%rdi),%%xmm0", 6, 1)
SSEL(sse_pcmpd, "pcmpeqd (%%rdi),%%xmm0", 7, 1) SSEL(sse_pminub, "pminub (%%rdi),%%xmm0", 8, 1)
SSES(sse_stu, "movdqu %%xmm0,(%%rdi)", 0) SSES(sse_stups, "movups %%xmm0,(%%rdi)", 0)
SSES(sse_sta, "movdqa %%xmm0,(%%rdi)", 1) SSES(sse_staps, "movaps %%xmm0,(%%rdi)", 1)
SSER(sse_rmov, "movdqa %%xmm1,%%xmm0", 0) SSER(sse_rxor, "pxor %%xmm1,%%xmm0", 1) SSER(sse_rand, "pand %%xmm1,%%xmm0", 2)
SSER(sse_ror, "por %%xmm1,%%xmm0", 3) SSER(sse_randn, "pandn %%xmm1,%%xmm0", 4) SSER(sse_rcmpb, "pcmpeqb %%xmm1,%%xmm0", 5)
SSER(sse_rminub, "pminub %%xmm1,%%xmm0", 8) SSER(sse_rmovaps, "movaps %%xmm1,%%xmm0", 0)
static void sse_movmsk(void)
{
	for (unsigned rep = 0; rep < 60; rep++) {
		unsigned char a[16], m[16];
		u64 got = ~0ull, want = 0;
		sse_fill(a, m);
		for (int i = 0; i < 16; i++) want |= (u64)(a[i] >> 7) << i;
		asm volatile("movdqu (%1),%%xmm0\n\t mov $-1,%%rax\n\t pmovmskb %%xmm0,%%eax\n\t mov %%rax,%0"
			     : "=r"(got) : "r"(a) : "rax", "xmm0", "memory");
		checks++;
		if (got != want) bad_mem("pmovmskb", 0, *(u64 *)a, got, want);
	}
}

int main(void)
{
	fillpg();
	RUN(add, 0); RUN(or, 1); RUN(and, 2); RUN(sub, 3); RUN(xor, 4); RUN(cmp, 5); RUN(test, 6);
	RUN(add9, 0); RUN(sub9, 3); RUN(xor9, 4); RUN(cmp9, 5); RUN(and9, 2);
	RUNI(addi8, 0, -5); RUNI(addi32, 0, 0x12345678); RUNI(subi8, 3, 3); RUNI(subi32, 3, -0x1234567);
	RUNI(andi8, 2, -16); RUNI(andi32, 2, 0x7fff0000); RUNI(ori32, 1, (int32_t)0x80000001); RUNI(xori8, 4, -1);
	RUNI(cmpi8, 5, 100); RUNI(cmpi32, 5, -0x7fffff); RUNI(testi32, 6, (int32_t)0x80000000);
	RUNI(addax, 0, 0x7ffffff0); RUNI(cmpax, 5, 0x1000); RUNI(testax, 6, 0x100);
	check_incdec("inc_64", inc_64, 0, 64); check_incdec("inc_32", inc_32, 0, 32);
	check_incdec("dec_64", dec_64, 1, 64); check_incdec("dec_32", dec_32, 1, 32);
	check_mov("mov_rr64", mov_rr64); check_mov("mov_rr32", mov_rr32); check_mov("mov_rl64", mov_rl64);
	check_mov("mov_i64", mov_i64); check_mov("mov_i32", mov_i32); check_mov("mov_c7_64", mov_c7_64);
	check_mov("mov_c7_32", mov_c7_32); check_mov("mov_c7_r9", mov_c7_r9); check_mov("movsxd", movsxd);
	check_mov("movsxd9", movsxd9);
	CLEA(lea1); CLEA(lea2); CLEA(lea3); CLEA(lea4); CLEA(lea5); CLEA(lea6); CLEA(lea7); CLEA(lea8); CLEA(lea9);
	CLEA(lea10); CLEA(lea11); CLEA(lea12); CLEA(lea13); CLEA(lea14);
	CJ(o, 0, 64, 1); CJ(no, 1, 64, 1); CJ(b, 2, 64, 1); CJ(ae, 3, 64, 1); CJ(e, 4, 64, 1); CJ(ne, 5, 64, 1);
	CJ(be, 6, 64, 1); CJ(a, 7, 64, 1); CJ(s, 8, 64, 1); CJ(ns, 9, 64, 1); CJ(l, 12, 64, 1); CJ(ge, 13, 64, 1);
	CJ(le, 14, 64, 1); CJ(g, 15, 64, 1); CJ(p, 10, 64, 0); CJ(np, 11, 64, 0); CJ(p32, 10, 32, 2);
	CJ(np32, 11, 32, 3); CJ(l32, 12, 32, 1); CJ(a32, 7, 32, 0); CJ(o32, 0, 32, 0);
	m_ld64(); m_ld32(); m_ld64d(); m_ldidx(); m_st64(); m_st32(); m_sti64(); m_sti32();
	m_add_rm(); m_add32_rm(); m_sub_rm(); m_cmp_rm(); m_and_rm(); m_xor_rm(); m_or_rm();
	m_add_mr(); m_add32_mr(); m_sub_mr(); m_cmp_mr(); m_cmp32_mr(); m_and_mr(); m_xor_mr(); m_or_mr();
	m_addi8(); m_addi32(); m_cmpi8(); m_cmpi32(); m_subi8(); m_andi32();
	m_test_mr(); m_test32_mr(); m_testi32(); m_testi64(); m_r9(); m_sib();
	shl64_1(); shl64_5(); shl64_63(); shl32_1(); shl32_7(); shl32_31(); shr64_1(); shr64_9(); shr64_63();
	shr32_1(); shr32_4(); shr32_31(); sar64_1(); sar64_12(); sar64_63(); sar32_1(); sar32_3(); sar32_31();
	movzx_b32(); movzx_b64(); movzx_w32(); movzx_w64(); movsx_b32(); movsx_b64(); movsx_w32(); movsx_w64(); movzx_sil();
	m_movzxb(); m_movzxw64(); m_movsxb32(); m_movsxb64(); m_movsxw32(); m_movsxw64();
	cm_o(); cm_no(); cm_b(); cm_ae(); cm_e(); cm_ne(); cm_be(); cm_a(); cm_s(); cm_ns(); cm_p(); cm_np();
	cm_l(); cm_ge(); cm_le(); cm_g();
	sse_ldu(); sse_ldups(); sse_lda(); sse_ldaps(); sse_pxor(); sse_pand(); sse_por(); sse_pandn(); sse_pcmpb(); sse_pcmpw();
	sse_pcmpd(); sse_pminub(); sse_stu(); sse_stups(); sse_sta(); sse_staps(); sse_rmov(); sse_rxor(); sse_rand(); sse_ror();
	sse_randn(); sse_rcmpb(); sse_rminub(); sse_rmovaps(); sse_movmsk();
	check_stack();
	printf(fails ? "FAIL (%d of %d checks)\n" : "PASS (%d checks)\n", fails ? fails : checks, checks);
	return !!fails;
}
