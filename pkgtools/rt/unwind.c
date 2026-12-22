/*
 * _Unwind_Backtrace for programs that ask for one (Rust's std, Firefox): a Wasm program can't see its own call
 * stack, so there are no frames. LLVM's libunwind for Wasm leaves the function out.
 */
int _Unwind_Backtrace(void *trace, void *arg)
{
	(void)trace; (void)arg;
	return 5;	/* _URC_END_OF_STACK */
}

/* Other parts of the interface that only make sense in such a trace. */
void *_Unwind_FindEnclosingFunction(void *pc)
{
	(void)pc;
	return 0;
}

unsigned long _Unwind_GetCFA(void *context)
{
	(void)context;
	return 0;
}
