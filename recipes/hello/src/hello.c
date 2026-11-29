#include <stdio.h>
#include <sys/utsname.h>

int main(int argc, char **argv)
{
	struct utsname u;

	uname(&u);
	printf("Hello from Wasm Linux!\n");
	printf("I am a native WebAssembly program running on %s %s (%s).\n",
	       u.sysname, u.release, u.machine);
	if (argc > 1)
		printf("You said: %s\n", argv[1]);
	return 0;
}
