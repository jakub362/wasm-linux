/* The exception tag thrown by __wasm_longjmp (see sjlj.c). */
.globl __c_longjmp
#ifdef __wasm64__
.tagtype __c_longjmp i64
#else
.tagtype __c_longjmp i32
#endif
__c_longjmp:
