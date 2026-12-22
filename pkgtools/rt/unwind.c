/*
 * _Unwind_Backtrace for programs that ask for one (Rust's std, Firefox): a Wasm program can't see its own call
 * stack, so there are no frames. LLVM's libunwind for Wasm leaves the function out.
 */
int _Unwind_Backtrace(void *trace, void *arg)
{
	(void)trace; (void)arg;
	return 5;	/* _URC_END_OF_STACK */
}
