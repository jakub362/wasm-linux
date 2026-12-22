/* A small libffi for Wasm Linux; see ffi.h. */
#include "ffi.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define T(name, sz, kind) ffi_type ffi_type_##name = { sz, sz ? sz : 1, kind, NULL }
T(void, 1, FFI_TYPE_VOID);
T(pointer, 4, FFI_TYPE_POINTER);
T(uint8, 1, FFI_TYPE_UINT8);
T(sint8, 1, FFI_TYPE_SINT8);
T(uint16, 2, FFI_TYPE_UINT16);
T(sint16, 2, FFI_TYPE_SINT16);
T(uint32, 4, FFI_TYPE_UINT32);
T(sint32, 4, FFI_TYPE_SINT32);
T(uint64, 8, FFI_TYPE_UINT64);
T(sint64, 8, FFI_TYPE_SINT64);
T(float, 4, FFI_TYPE_FLOAT);
T(double, 8, FFI_TYPE_DOUBLE);

#define MAX_ARGS 24

/* Integer-like types up to 32 bits: passed as i32 in Wasm. */
static int is_word(const ffi_type *t)
{
#ifdef WL_FFI_FPCAST
	return t->type != FFI_TYPE_STRUCT && t->type != FFI_TYPE_VOID;
#endif
	switch (t->type) {
	case FFI_TYPE_INT: case FFI_TYPE_POINTER:
	case FFI_TYPE_UINT8: case FFI_TYPE_SINT8: case FFI_TYPE_UINT16: case FFI_TYPE_SINT16:
	case FFI_TYPE_UINT32: case FFI_TYPE_SINT32:
		return 1;
	}
	return 0;
}

ffi_status ffi_prep_cif(ffi_cif *cif, ffi_abi abi, unsigned int nargs, ffi_type *rtype, ffi_type **atypes)
{
	unsigned i;

	if (abi != FFI_DEFAULT_ABI)
		return FFI_BAD_ABI;
	if (nargs > MAX_ARGS || (rtype->type != FFI_TYPE_VOID && !is_word(rtype)))
		return FFI_BAD_TYPEDEF;
	for (i = 0; i < nargs; i++)
		if (!is_word(atypes[i]))
			return FFI_BAD_TYPEDEF;
	cif->abi = abi;
	cif->nargs = nargs;
	cif->arg_types = atypes;
	cif->rtype = rtype;
	cif->bytes = nargs * 8;
	cif->flags = 0;
	return FFI_OK;
}

void *ffi_closure_alloc(size_t size, void **code)
{
	(void)size;
	*code = NULL;
	return NULL;
}

void ffi_closure_free(void *closure)
{
	(void)closure;
}

ffi_status ffi_prep_closure_loc(ffi_closure *closure, ffi_cif *cif, void (*fun)(ffi_cif *, void *, void **, void *),
	void *user_data, void *codeloc)
{
	(void)closure; (void)cif; (void)fun; (void)user_data; (void)codeloc;
	return FFI_BAD_ABI;
}

#ifdef WL_FFI_FPCAST
/*
 * For programs linked with WL_FPCAST=1 (GLib and GTK, docs/GTK.md). There every function in the table has one type,
 * all i64, and the wrappers of wasm-fpcast turn each value back into what the function takes: a float is the bits of the
 * float, a double the bits of the double. So one call shape does for every combination of types.
 */
#define P4(x) x, x, x, x
#define P24(x) P4(x), P4(x), P4(x), P4(x), P4(x), P4(x)

static uint64_t load_any(const ffi_type *t, const void *p)
{
	uint64_t v = 0;

	switch (t->type) {
	case FFI_TYPE_UINT8: return *(const uint8_t *)p;
	case FFI_TYPE_SINT8: return (uint32_t)(int32_t)*(const int8_t *)p;
	case FFI_TYPE_UINT16: return *(const uint16_t *)p;
	case FFI_TYPE_SINT16: return (uint32_t)(int32_t)*(const int16_t *)p;
	default: memcpy(&v, p, t->size); return v;
	}
}

/* cif->flags: 1 + the number of fixed arguments of a variadic function, 0 for the others. */
ffi_status ffi_prep_cif_var(ffi_cif *cif, ffi_abi abi, unsigned int nfixed, unsigned int ntotal, ffi_type *rtype,
	ffi_type **atypes)
{
	ffi_status r = ffi_prep_cif(cif, abi, ntotal, rtype, atypes);

	if (r == FFI_OK && (nfixed > ntotal || nfixed >= MAX_ARGS))
		r = FFI_BAD_TYPEDEF;
	cif->flags = nfixed + 1;
	return r;
}

void ffi_call(ffi_cif *cif, void (*fn)(void), void *rvalue, void **avalue)
{
	uint64_t a[MAX_ARGS] = {0}, var[MAX_ARGS], r;
	unsigned i, fixed = cif->flags ? cif->flags - 1 : cif->nargs;
	char *v = (char *)var;

	for (i = 0; i < fixed; i++)
		a[i] = load_any(cif->arg_types[i], avalue[i]);
	/* The others are in memory, each at its alignment, and the function gets a pointer to them. */
	for (; i < cif->nargs; i++) {
		uint64_t x = load_any(cif->arg_types[i], avalue[i]);
		size_t n = cif->arg_types[i]->size == 8 ? 8 : 4;

		v = (char *)(((uintptr_t)v + n - 1) & -n);
		memcpy(v, &x, n);
		v += n;
	}
	if (cif->flags)
		a[fixed] = (uintptr_t)var;
	r = ((uint64_t (*)(P24(uint64_t)))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11],
		a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23]);
	/* Little endian: the low bytes come first; small results are widened to ffi_arg. */
	if (rvalue && cif->rtype->type != FFI_TYPE_VOID)
		memcpy(rvalue, &r, cif->rtype->size == 8 ? 8 : 4);
}
#else
ffi_status ffi_prep_cif_var(ffi_cif *cif, ffi_abi abi, unsigned int nfixed, unsigned int ntotal, ffi_type *rtype,
	ffi_type **atypes)
{
	(void)cif; (void)abi; (void)nfixed; (void)ntotal; (void)rtype; (void)atypes;
	return FFI_BAD_ABI;
}

static uint32_t load_word(const ffi_type *t, const void *p)
{
	switch (t->type) {
	case FFI_TYPE_UINT8: return *(const uint8_t *)p;
	case FFI_TYPE_SINT8: return (uint32_t)(int32_t)*(const int8_t *)p;
	case FFI_TYPE_UINT16: return *(const uint16_t *)p;
	case FFI_TYPE_SINT16: return (uint32_t)(int32_t)*(const int16_t *)p;
	default: { uint32_t v; memcpy(&v, p, 4); return v; }
	}
}

typedef uint32_t W;

static void call_void(void (*fn)(void), unsigned n, const W *a)
{
	switch (n) {
	case 0: ((void (*)(void))fn)(); break;
	case 1: ((void (*)(W))fn)(a[0]); break;
	case 2: ((void (*)(W, W))fn)(a[0], a[1]); break;
	case 3: ((void (*)(W, W, W))fn)(a[0], a[1], a[2]); break;
	case 4: ((void (*)(W, W, W, W))fn)(a[0], a[1], a[2], a[3]); break;
	case 5: ((void (*)(W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4]); break;
	case 6: ((void (*)(W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5]); break;
	case 7: ((void (*)(W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]); break;
	case 8: ((void (*)(W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]); break;
	case 9: ((void (*)(W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]); break;
	case 10: ((void (*)(W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]); break;
	case 11: ((void (*)(W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); break;
	case 12: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]); break;
	case 13: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12]); break;
	case 14: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]); break;
	case 15: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14]); break;
	case 16: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15]); break;
	case 17: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16]); break;
	case 18: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17]); break;
	case 19: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18]); break;
	case 20: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19]); break;
	case 21: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20]); break;
	case 22: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21]); break;
	case 23: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22]); break;
	case 24: ((void (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23]); break;
	default: abort();
	}
}

static W call_word(void (*fn)(void), unsigned n, const W *a)
{
	switch (n) {
	case 0: return ((W (*)(void))fn)();
	case 1: return ((W (*)(W))fn)(a[0]);
	case 2: return ((W (*)(W, W))fn)(a[0], a[1]);
	case 3: return ((W (*)(W, W, W))fn)(a[0], a[1], a[2]);
	case 4: return ((W (*)(W, W, W, W))fn)(a[0], a[1], a[2], a[3]);
	case 5: return ((W (*)(W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4]);
	case 6: return ((W (*)(W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5]);
	case 7: return ((W (*)(W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
	case 8: return ((W (*)(W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	case 9: return ((W (*)(W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
	case 10: return ((W (*)(W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
	case 11: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]);
	case 12: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
	case 13: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12]);
	case 14: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]);
	case 15: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14]);
	case 16: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15]);
	case 17: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16]);
	case 18: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17]);
	case 19: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18]);
	case 20: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19]);
	case 21: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20]);
	case 22: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21]);
	case 23: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22]);
	case 24: return ((W (*)(W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W))fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23]);
	default: abort();
	}
}

void ffi_call(ffi_cif *cif, void (*fn)(void), void *rvalue, void **avalue)
{
	W a[MAX_ARGS];
	unsigned i;

	for (i = 0; i < cif->nargs; i++)
		a[i] = load_word(cif->arg_types[i], avalue[i]);
	if (cif->rtype->type == FFI_TYPE_VOID) {
		call_void(fn, cif->nargs, a);
	} else {
		W r = call_word(fn, cif->nargs, a);
		/* libffi widens small results to ffi_arg (a 32-bit word here). */
		if (rvalue)
			memcpy(rvalue, &r, 4);
	}
}
#endif
