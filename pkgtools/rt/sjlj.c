/*
 * setjmp/longjmp for Wasm Linux programs, using Wasm exception handling.
 *
 * Compile programs with: -mllvm -wasm-enable-sjlj -mexception-handling
 * LLVM then rewrites setjmp() calls into saveSetjmp()/testSetjmp() and
 * longjmp() into __wasm_longjmp(), which throws the __c_longjmp tag
 * (defined in c_longjmp.S). This is the runtime part those rewrites expect
 * (same contract as LLVM 18 / Emscripten's emscripten_setjmp.c).
 *
 * musl's own setjmp is a no-op and its longjmp aborts on this port.
 */
#include <stdint.h>
#include <stdlib.h>

static uint32_t temp_ret0;

void setTempRet0(uint32_t value)
{
	temp_ret0 = value;
}

uint32_t getTempRet0(void)
{
	return temp_ret0;
}

typedef struct TableEntry {
	uintptr_t id;
	uint32_t label;
} TableEntry;

static uintptr_t setjmp_id;

/* Records a setjmp() call site. The table is malloc'd by the generated code
 * (size entries + 1 terminator) and grown here when full. */
TableEntry *saveSetjmp(uintptr_t *env, uint32_t label, TableEntry *table,
		       uint32_t size)
{
	uint32_t i;

	setjmp_id++;
	*env = setjmp_id;
	for (i = 0; i < size; i++) {
		if (table[i].id == 0) {
			table[i].id = setjmp_id;
			table[i].label = label;
			table[i + 1].id = 0;
			setTempRet0(size);
			return table;
		}
	}
	size *= 2;
	table = realloc(table, sizeof(TableEntry) * (size + 1));
	if (!table)
		abort();
	setjmp_id--;
	table = saveSetjmp(env, label, table, size);
	setTempRet0(size);
	return table;
}

/* Returns the label of the setjmp() that produced id, or 0 if it isn't in
 * this function's table (then the longjmp continues to the caller). */
uint32_t testSetjmp(uintptr_t id, TableEntry *table, uint32_t size)
{
	uint32_t i;

	for (i = 0; i < size; i++) {
		uintptr_t curr = table[i].id;

		if (curr == 0)
			break;
		if (curr == id)
			return table[i].label;
	}
	return 0;
}

/*
 * LLVM 19+ (e.g. the on-device clang 21) uses a different contract:
 * setjmp records the call site and the function invocation in the jmp_buf.
 * Same layout as wasi-libc's rt.c. musl's jmp_buf is much larger than this.
 */
struct wl_jmp_buf_impl {
	void *func_invocation_id;
	uint32_t label;
};

void __wasm_setjmp(void *env, uint32_t label, void *func_invocation_id)
{
	struct wl_jmp_buf_impl *jb = env;

	if (label == 0 || func_invocation_id == 0)
		__builtin_trap();
	jb->func_invocation_id = func_invocation_id;
	jb->label = label;
}

uint32_t __wasm_setjmp_test(void *env, void *func_invocation_id)
{
	struct wl_jmp_buf_impl *jb = env;

	if (jb->label == 0 || func_invocation_id == 0)
		__builtin_trap();
	if (jb->func_invocation_id == func_invocation_id)
		return jb->label;
	return 0;
}

/* Both contracts catch a pointer to {env, val}, so one __wasm_longjmp
 * serves code from either LLVM version. */
struct __WasmLongjmpArgs {
	void *env;
	int val;
};

struct __WasmLongjmpArgs __wasm_longjmp_args;

void __wasm_longjmp(void *env, int val)
{
	/* longjmp(env, 0) must make setjmp return 1 */
	if (val == 0)
		val = 1;
	__wasm_longjmp_args.env = env;
	__wasm_longjmp_args.val = val;
	__builtin_wasm_throw(1, &__wasm_longjmp_args);
}
