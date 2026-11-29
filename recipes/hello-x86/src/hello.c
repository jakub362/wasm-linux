#include <stdio.h>
#include <sys/utsname.h>

int main(void)
{
	struct utsname u;

	uname(&u);
	printf("Hello from an x86-64 program on Wasm Linux!\n");
	printf("I was compiled for x86-64, and I think this machine is %s.\n", u.machine);
	return 0;
}
