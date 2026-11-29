/*
 * hostcc - C compiler for Wasm Linux, on the device.
 *
 * Installed as cc, gcc, clang, c99 (compiler driver) and ar, ranlib,
 * objdump, strip, wasm-ld (LLVM tools). The compiler itself (clang/lld built
 * as WebAssembly) runs in the browser next to this Linux; we talk to it via
 * the __wl_host_call import that the Wasm Linux runtime provides:
 *
 *   op 1 BEGIN -> job id     op 2 APPEND(job, bytes)    op 3 RUN(job) -> size
 *   op 4 READ(job, offset)   op 5 END(job)
 *
 * The request carries the arguments and the files of the current folder; the
 * result carries the exit code, stdout, stderr and the files the tool wrote.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern int32_t __wl_host_call(int32_t op, const void *in, uint32_t in_len,
			      void *out, uint32_t out_cap);

#define CHUNK 65536
#define MAX_FILE (8u << 20)
#define MAX_TOTAL (48u << 20)
#define SYSROOT "__wlsys"

static const char *prog = "cc";

static void die(const char *msg)
{
	fprintf(stderr, "%s: %s\n", prog, msg);
	exit(1);
}

/* ---- request writer (streams to the host in CHUNK pieces) ---- */

static uint32_t job;
static unsigned char out_buf[4 + CHUNK];
static size_t out_len;
static uint64_t total_sent;

static void flush_out(void)
{
	if (!out_len)
		return;
	memcpy(out_buf, &job, 4);
	if (__wl_host_call(2, out_buf, 4 + out_len, NULL, 0) < 0)
		die("compiler bridge error while sending files");
	total_sent += out_len;
	out_len = 0;
}

static void put(const void *data, size_t n)
{
	const unsigned char *p = data;

	while (n) {
		size_t take = CHUNK - out_len;

		if (take > n)
			take = n;
		memcpy(out_buf + 4 + out_len, p, take);
		out_len += take;
		p += take;
		n -= take;
		if (out_len == CHUNK)
			flush_out();
	}
}

static void put_u32(uint32_t v)
{
	put(&v, 4); /* wasm is little endian */
}

static void put_str(const char *s)
{
	put_u32(strlen(s));
	put(s, strlen(s));
}

static int put_file(const char *path, const char *name_in_tree)
{
	struct stat st;
	char buf[CHUNK];
	ssize_t n;
	int fd;

	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > MAX_FILE)
		return 0;
	if (total_sent + out_len + st.st_size > MAX_TOTAL)
		return 0;
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	put_str(name_in_tree);
	put_u32(st.st_size);
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		put(buf, n);
	close(fd);
	return 1;
}

/* Sends every regular file below dir (same filesystem, no hidden folders). */
static void put_tree(const char *dir, const char *prefix, dev_t dev)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (!d)
		return;
	while ((e = readdir(d))) {
		char path[PATH_MAX], name[PATH_MAX];
		struct stat st;

		if (e->d_name[0] == '.')
			continue;
		if (!strcmp(e->d_name, SYSROOT) || !strcmp(e->d_name, "__abs"))
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		snprintf(name, sizeof(name), "%s%s", prefix, e->d_name);
		if (lstat(path, &st) != 0 || st.st_dev != dev)
			continue;
		if (S_ISDIR(st.st_mode)) {
			char sub[PATH_MAX];

			snprintf(sub, sizeof(sub), "%s/", name);
			put_tree(path, sub, dev);
		} else if (S_ISREG(st.st_mode)) {
			put_file(path, name);
		}
	}
	closedir(d);
}

/* ---- result reader ---- */

static unsigned char in_buf[CHUNK];
static size_t in_len, in_pos;
static uint32_t result_size, result_off;

static void get(void *dst, size_t n)
{
	unsigned char *p = dst;

	while (n) {
		if (in_pos == in_len) {
			uint32_t req[2] = { job, result_off };
			int32_t got;

			if (result_off >= result_size)
				die("truncated result from compiler");
			got = __wl_host_call(4, req, sizeof(req), in_buf, sizeof(in_buf));
			if (got <= 0)
				die("compiler bridge error while reading result");
			result_off += got;
			in_len = got;
			in_pos = 0;
		}
		size_t take = in_len - in_pos;

		if (take > n)
			take = n;
		if (p) {
			memcpy(p, in_buf + in_pos, take);
			p += take;
		}
		in_pos += take;
		n -= take;
	}
}

static uint32_t get_u32(void)
{
	uint32_t v;

	get(&v, 4);
	return v;
}

static void copy_to_fd(int fd, uint32_t n)
{
	char buf[CHUNK];

	while (n) {
		uint32_t take = n < sizeof(buf) ? n : sizeof(buf);

		get(buf, take);
		if (fd >= 0 && write(fd, buf, take) < 0)
			fd = -1;
		n -= take;
	}
}

static void make_parents(char *path)
{
	for (char *s = path + 1; *s; s++) {
		if (*s == '/') {
			*s = 0;
			mkdir(path, 0755);
			*s = '/';
		}
	}
}

/* ---- arguments ---- */

static const char *cflags[] = {
	"--target=wasm32-unknown-unknown", "--sysroot=" SYSROOT, "-fPIC",
	"-D__linux__", "-D__unix__", "-D__unix",
	"-Xclang", "-target-feature", "-Xclang", "+atomics",
	"-Xclang", "-target-feature", "-Xclang", "+bulk-memory",
	"-mexception-handling", "-mllvm", "-wasm-enable-sjlj",
	"-include", SYSROOT "/include/wl_setjmp.h",
	"-D__builtin_return_address=(void*)",
	NULL
};

static const char *ldflags[] = {
	"-nostdlib", "-Wl,--undefined=__wl_ctors_in_libc", SYSROOT "/lib/libwlrt.a", "-L" SYSROOT "/lib", "-lc",
	SYSROOT "/lib/libclang_rt.builtins.a",
	"-Wl,-shared", "-Wl,-Bsymbolic", "-Wl,--experimental-pic", "-Wl,--no-gc-sections",
	"-Wl,--no-merge-data-segments",
	"-Wl,--no-entry", "-Wl,--export-all", "-Wl,--import-memory",
	"-Wl,--shared-memory", "-Wl,--max-memory=4294967296",
	"-Wl,--import-undefined", "-Wl,--import-table",
	NULL
};

static char cwd[PATH_MAX];
static size_t cwd_len;

/* Absolute paths inside the current folder become relative; other absolute
 * files travel as __abs/<path> and come back to the same place. */
static const char *map_path(const char *p, int send)
{
	static char buf[64][PATH_MAX];
	static int slot;
	char *out;

	if (p[0] != '/')
		return p;
	if (!strncmp(p, cwd, cwd_len) && p[cwd_len] == '/')
		return p + cwd_len + 1;
	out = buf[slot++ % 64];
	snprintf(out, PATH_MAX, "__abs%s", p);
	if (send)
		put_file(p, out);
	return out;
}

static int has_suffix(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);

	return a >= b && !strcmp(s + a - b, suf);
}

static int is_input(const char *a)
{
	static const char *ext[] = { ".c", ".o", ".a", ".s", ".S", ".i", ".cc", ".cpp", ".cxx", ".C", NULL };

	if (a[0] == '-')
		return 0;
	for (int i = 0; ext[i]; i++)
		if (has_suffix(a, ext[i]))
			return 1;
	return 0;
}

int main(int argc, char **argv)
{
	const char *tool;
	int driver, link = 0, inputs = 0, nargs = 0, argi = 1;
	const char **args;
	int32_t r;

	prog = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	tool = prog;
	if (!strcmp(prog, "hostcc")) {
		if (argc < 2)
			die("usage: hostcc <clang|ar|ranlib|nm|objdump|strip|wasm-ld> [args]");
		tool = argv[1];
		argi = 2;
	}
	driver = !strcmp(tool, "cc") || !strcmp(tool, "gcc") || !strcmp(tool, "clang") || !strcmp(tool, "c99");

	if (!getcwd(cwd, sizeof(cwd)))
		die("cannot get the current folder");
	cwd_len = strlen(cwd);
	if (cwd_len == 1)
		cwd_len = 0; /* "/" */

	if (driver) {
		int compile_only = 0;

		for (int i = argi; i < argc; i++) {
			const char *a = argv[i];

			if (!strcmp(a, "-c") || !strcmp(a, "-S") || !strcmp(a, "-E") ||
			    !strcmp(a, "-M") || !strcmp(a, "-MM"))
				compile_only = 1;
			if (is_input(a))
				inputs++;
		}
		link = !compile_only && inputs > 0;
	}

	if (access("/tmp/.cc-warm", F_OK) != 0) {
		int fd;

		fprintf(stderr, "%s: the first run loads clang into your browser (about 26 MB), give it a moment...\n", prog);
		fd = open("/tmp/.cc-warm", O_CREAT | O_WRONLY, 0644);
		if (fd >= 0)
			close(fd);
	}

	r = __wl_host_call(1, NULL, 0, NULL, 0);
	if (r == -38)
		die("this page has no compiler bridge (open Wasm Linux from its website)");
	if (r <= 0)
		die("compiler bridge is not available");
	job = r;

	args = calloc(argc + 64, sizeof(*args));
	if (!args)
		die("out of memory");

	put((const char *)"WLC1", 4);

	/* Arguments first. Files named by absolute path are sent right away
	 * (map_path), so the argument list is built before writing its count. */
	args[nargs++] = driver ? "clang" : tool;
	if (driver) {
		for (int i = 0; cflags[i]; i++)
			args[nargs++] = cflags[i];
		if (link)
			args[nargs++] = SYSROOT "/lib/crt1.o";
	}
	for (int i = argi; i < argc; i++) {
		const char *a = argv[i];

		if (!strncmp(a, "-I/", 3) || !strncmp(a, "-L/", 3) || !strncmp(a, "-o/", 3)) {
			char *both = malloc(strlen(a) + 8);
			const char *m = map_path(a + 2, 0);

			sprintf(both, "%.2s%s", a, m);
			args[nargs++] = both;
		} else if (a[0] == '/') {
			args[nargs++] = a; /* mapped below, after the header */
		} else {
			args[nargs++] = a;
		}
	}
	if (link)
		for (int i = 0; ldflags[i]; i++)
			args[nargs++] = ldflags[i];

	put_u32(nargs);
	for (int i = 0; i < nargs; i++)
		put_str(args[i][0] == '/' ? map_path(args[i], 0) : args[i]);

	/* Files: absolute inputs, then the current folder. */
	for (int i = 0; i < nargs; i++)
		if (args[i][0] == '/' && access(args[i], R_OK) == 0)
			map_path(args[i], 1);
	{
		struct stat st;

		if (cwd_len && stat(".", &st) == 0)
			put_tree(".", "", st.st_dev);
	}
	put_u32(0);
	flush_out();

	/* Run it. */
	{
		uint32_t req = job;

		r = __wl_host_call(3, &req, 4, NULL, 0);
	}
	if (r < 0)
		die("the compiler failed to run (see the browser console)");
	result_size = r;

	{
		char magic[4];
		int32_t code;
		uint32_t n;

		get(magic, 4);
		if (memcmp(magic, "WLR1", 4))
			die("bad result from compiler");
		code = (int32_t)get_u32();
		n = get_u32();
		copy_to_fd(1, n);
		n = get_u32();
		copy_to_fd(2, n);

		for (;;) {
			char path[PATH_MAX];
			uint32_t plen = get_u32(), mode, len;
			int fd;

			if (!plen)
				break;
			if (plen >= sizeof(path) - 2)
				die("bad path in result");
			get(path, plen);
			path[plen] = 0;
			mode = get_u32();
			len = get_u32();
			if (!strncmp(path, "__abs/", 6))
				memmove(path, path + 5, strlen(path + 5) + 1);
			make_parents(path);
			fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, mode);
			if (fd < 0)
				fprintf(stderr, "%s: cannot write %s: %s\n", prog, path, strerror(errno));
			copy_to_fd(fd, len);
			if (fd >= 0) {
				fchmod(fd, mode);
				close(fd);
			}
		}

		{
			uint32_t req = job;

			__wl_host_call(5, &req, 4, NULL, 0);
		}
		return code;
	}
}
