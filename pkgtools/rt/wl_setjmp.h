/* Force-included by wasm-cc. LLVM's Wasm setjmp lowering only recognises
 * setjmp/longjmp, so map the sig* variants onto them (the signal mask is not
 * saved or restored).
 *
 * This must not include any libc header: it is seen before the source file's
 * own feature macros (_GNU_SOURCE, _DEFAULT_SOURCE...), and including
 * <features.h> this early would lock in the wrong ones. The macros are safe
 * before <setjmp.h>: its declarations of sigsetjmp/_setjmp/... just turn into
 * redeclarations of setjmp/longjmp. */
#ifndef WL_SETJMP_H
#define WL_SETJMP_H
#define sigsetjmp(env, savemask) setjmp(env)
#define siglongjmp(env, val) longjmp(env, val)
#define _setjmp(env) setjmp(env)
#define _longjmp(env, val) longjmp(env, val)
#endif
