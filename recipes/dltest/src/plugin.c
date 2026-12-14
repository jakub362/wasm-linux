/* A plugin: imports from the program (host_counter, host_log), exports a function, a variable and a function pointer. */
extern int host_counter;
extern int host_log(const char *s);
static int local_state = 5;
int plug_value = 77;
int plug_add(int a, int b) { host_counter++; host_log("plug_add called"); return a + b + local_state; }
int (*plug_fp)(int, int) = plug_add;
__attribute__((constructor)) static void init(void) { host_log("plugin constructor"); }
