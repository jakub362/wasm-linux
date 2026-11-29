/*
 * musl's Wasm crt calls __main_argc_argv(argc, argv), which is the name clang
 * gives main(int, char **). A program written as main(void) gets the name
 * __original_main instead, so nothing defines __main_argc_argv and the call
 * traps. This object lives in its own archive member, so the linker only
 * pulls it in when __main_argc_argv is missing.
 */
int __original_main(void);

int __main_argc_argv(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return __original_main();
}
