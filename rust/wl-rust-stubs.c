/* std asks for libunwind symbols (backtraces, personality); with panic=abort none of them run. */
typedef unsigned long uw_word;
int _Unwind_Backtrace(void *fn, void *arg) { (void)fn; (void)arg; return 5; }
void *_Unwind_FindEnclosingFunction(void *pc) { (void)pc; return 0; }
uw_word _Unwind_GetCFA(void *ctx) { (void)ctx; return 0; }
int __gxx_personality_wasm0(void) { return 0; }

