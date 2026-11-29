/*
 * pkgfetch: download a file from the website this system runs in, through the
 * page (there is no network device). Used by pkg: packages stay on the website
 * until they are installed, so the boot download carries only the index.
 *
 *   pkgfetch pkgs/<file> <destination>
 *
 * Host calls (see wl_host_call in web/index.html): op 1 BEGIN -> job id,
 * op 6 FETCH(job, path) -> size, op 4 READ(job, offset) -> bytes, op 5 END(job).
 * The page only serves paths below pkgs/.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int32_t __wl_host_call(int32_t op, const void *in, uint32_t in_len,
			      void *out, uint32_t out_cap);

enum { OP_BEGIN = 1, OP_READ = 4, OP_END = 5, OP_FETCH = 6 };
#define CHUNK (1u << 20)

static int fail(const char *what, const char *detail)
{
	fprintf(stderr, "pkgfetch: %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return fail("usage: pkgfetch pkgs/<file> <destination>", NULL);

	int32_t job = __wl_host_call(OP_BEGIN, NULL, 0, NULL, 0);
	if (job <= 0)
		return fail("the page didn't answer (not running in the Wasm Linux page?)", NULL);

	size_t path_len = strlen(argv[1]);
	unsigned char *req = malloc(4 + path_len);
	if (!req)
		return fail("out of memory", NULL);
	memcpy(req, &job, 4);
	memcpy(req + 4, argv[1], path_len);
	int32_t size = __wl_host_call(OP_FETCH, req, 4 + path_len, NULL, 0);
	free(req);
	if (size < 0) {
		__wl_host_call(OP_END, &job, 4, NULL, 0);
		return fail(size == -ENOENT ? "not on the website" :
			    size == -EINVAL ? "not a path below pkgs/" : "download failed", argv[1]);
	}

	int fd = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return fail(strerror(errno), argv[2]);
	unsigned char *chunk = malloc(CHUNK);
	if (!chunk)
		return fail("out of memory", NULL);
	for (uint32_t off = 0; off < (uint32_t)size;) {
		uint32_t read_req[2] = { (uint32_t)job, off };
		int32_t n = __wl_host_call(OP_READ, read_req, sizeof read_req, chunk, CHUNK);
		if (n <= 0)
			return fail("reading from the page failed", argv[1]);
		for (int32_t done = 0; done < n;) {
			ssize_t w = write(fd, chunk + done, n - done);
			if (w < 0)
				return fail(strerror(errno), argv[2]);
			done += w;
		}
		off += n;
	}
	__wl_host_call(OP_END, &job, 4, NULL, 0);
	if (close(fd) < 0)
		return fail(strerror(errno), argv[2]);
	return 0;
}
