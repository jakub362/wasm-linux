/*
 * A small libffi for Wasm Linux.
 *
 * WebAssembly calls through a function pointer only if the call's type matches
 * the function's type exactly, so a generic "call with these arguments" has to
 * pick a call of the right shape. This covers what libwayland needs: up to 24
 * arguments that are all 32 bits wide (ints, pointers, fds, wl_fixed_t) and a
 * void or 32-bit result. Anything else (64-bit integers, floating point,
 * structs) makes ffi_prep_cif() fail with FFI_BAD_TYPEDEF.
 */
#ifndef WL_FFI_H
#define WL_FFI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ffi_abi { FFI_FIRST_ABI = 0, FFI_DEFAULT_ABI = 1, FFI_LAST_ABI } ffi_abi;
typedef enum ffi_status { FFI_OK = 0, FFI_BAD_TYPEDEF, FFI_BAD_ABI, FFI_BAD_ARGTYPE } ffi_status;

#define FFI_TYPE_VOID 0
#define FFI_TYPE_INT 1
#define FFI_TYPE_FLOAT 2
#define FFI_TYPE_DOUBLE 3
#define FFI_TYPE_UINT8 5
#define FFI_TYPE_SINT8 6
#define FFI_TYPE_UINT16 7
#define FFI_TYPE_SINT16 8
#define FFI_TYPE_UINT32 9
#define FFI_TYPE_SINT32 10
#define FFI_TYPE_UINT64 11
#define FFI_TYPE_SINT64 12
#define FFI_TYPE_STRUCT 13
#define FFI_TYPE_POINTER 14

typedef struct _ffi_type {
	size_t size;
	unsigned short alignment;
	unsigned short type;
	struct _ffi_type **elements;
} ffi_type;

typedef struct {
	ffi_abi abi;
	unsigned nargs;
	ffi_type **arg_types;
	ffi_type *rtype;
	unsigned bytes;
	unsigned flags;
} ffi_cif;

typedef unsigned long ffi_arg;
typedef signed long ffi_sarg;

extern ffi_type ffi_type_void, ffi_type_pointer;
extern ffi_type ffi_type_uint8, ffi_type_sint8, ffi_type_uint16, ffi_type_sint16;
extern ffi_type ffi_type_uint32, ffi_type_sint32, ffi_type_uint64, ffi_type_sint64;
extern ffi_type ffi_type_float, ffi_type_double;
#define ffi_type_uchar ffi_type_uint8
#define ffi_type_schar ffi_type_sint8
#define ffi_type_ushort ffi_type_uint16
#define ffi_type_sshort ffi_type_sint16
#define ffi_type_uint ffi_type_uint32
#define ffi_type_sint ffi_type_sint32
#define ffi_type_ulong ffi_type_uint32
#define ffi_type_slong ffi_type_sint32

#define FFI_FN(f) ((void (*)(void))(f))

ffi_status ffi_prep_cif(ffi_cif *cif, ffi_abi abi, unsigned int nargs, ffi_type *rtype, ffi_type **atypes);
/* Variadic functions: only in the version for WL_FPCAST=1 programs, FFI_BAD_ABI in the other. */
ffi_status ffi_prep_cif_var(ffi_cif *cif, ffi_abi abi, unsigned int nfixed, unsigned int ntotal, ffi_type *rtype,
	ffi_type **atypes);
void ffi_call(ffi_cif *cif, void (*fn)(void), void *rvalue, void **avalue);

/*
 * Closures would need a new Wasm function for each. Programs that ask for them compile, and get an error at run time:
 * ffi_closure_alloc() returns NULL.
 */
typedef struct {
	ffi_cif *cif;
	void (*fun)(ffi_cif *, void *, void **, void *);
	void *user_data;
} ffi_closure;

void *ffi_closure_alloc(size_t size, void **code);
void ffi_closure_free(void *closure);
ffi_status ffi_prep_closure_loc(ffi_closure *closure, ffi_cif *cif, void (*fun)(ffi_cif *, void *, void **, void *),
	void *user_data, void *codeloc);

#ifdef __cplusplus
}
#endif

#endif
