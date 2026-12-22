/*
 * dlopen() and friends on top of wlmod.c (docs/JIT.md). A plugin is a Wasm module linked with
 * WL_PLUGIN=1 (wasm-cc); the program that loads it is linked with WL_DYNAMIC=1, so it exports what the plugin
 * imports. dlclose() only counts: a module's table entries and memory stay (code may still hold pointers).
 */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "wlmod.h"

struct lib {
	struct lib *next;
	char *path;
	int id, refs;
};

static struct lib *libs;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char errbuf[256];
static int have_error;

static void set_error(const char *fmt, const char *a, int e)
{
	snprintf(errbuf, sizeof errbuf, fmt, a, e ? strerror(e) : "");
	have_error = 1;
}

char *dlerror(void)
{
	if (!have_error)
		return NULL;
	have_error = 0;
	return errbuf;
}

static int uleb(const uint8_t *p, size_t n, size_t *pos, uint32_t *v)
{
	uint32_t r = 0;
	int shift = 0;
	while (*pos < n) {
		uint8_t c = p[(*pos)++];
		r |= (uint32_t)(c & 0x7f) << shift;
		shift += 7;
		if (!(c & 0x80)) {
			*v = r;
			return 0;
		}
	}
	return -1;
}

static void *open_lib(const char *path, int depth);

/* The libraries the module needs (the "needed" subsection of dylink.0, the module's first section), loaded first. */
static void load_needed(const uint8_t *b, size_t n, const char *from, int depth)
{
	size_t pos = 8;
	uint32_t size, nl;
	if (pos >= n || b[pos++] != 0 || uleb(b, n, &pos, &size))
		return;
	size_t end = pos + size;
	if (end > n || uleb(b, end, &pos, &nl) || pos + nl > end || nl != 8 || memcmp(b + pos, "dylink.0", 8))
		return;
	pos += nl;
	while (pos < end) {
		uint8_t type = b[pos++];
		uint32_t sz, count;
		if (uleb(b, end, &pos, &sz) || pos + sz > end)
			return;
		size_t sub_end = pos + sz;
		if (type == 2 && !uleb(b, sub_end, &pos, &count)) {  /* WASM_DYLINK_NEEDED */
			while (count-- && pos < sub_end) {
				uint32_t l;
				if (uleb(b, sub_end, &pos, &l) || pos + l > sub_end)
					return;
				char name[256], full[512];
				snprintf(name, sizeof name, "%.*s", (int)l, (const char *)b + pos);
				pos += l;
				const char *slash = strrchr(from, '/');
				if (strchr(name, '/'))
					snprintf(full, sizeof full, "%s", name);
				else if (slash)
					snprintf(full, sizeof full, "%.*s/%s", (int)(slash - from), from, name);
				else
					snprintf(full, sizeof full, "%s", name);
				if (access(full, R_OK))
					snprintf(full, sizeof full, "/usr/lib/%s", name);
				open_lib(full, depth + 1);
			}
		}
		pos = sub_end;
	}
}

static void *open_lib(const char *path, int depth)
{
	if (depth > 16) {
		set_error("%s: dependencies too deep%s", path, 0);
		return NULL;
	}
	pthread_mutex_lock(&mu);
	for (struct lib *l = libs; l; l = l->next)
		if (!strcmp(l->path, path)) {
			l->refs++;
			pthread_mutex_unlock(&mu);
			return (void *)(uintptr_t)(l->id + 1);
		}
	pthread_mutex_unlock(&mu);

	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || st.st_size < 8) {
		set_error("%s: cannot open shared object file: %s", path, errno ? errno : ENOENT);
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	uint8_t *buf = malloc(st.st_size);
	size_t got = 0;
	while (buf && got < (size_t)st.st_size) {
		ssize_t r = read(fd, buf + got, st.st_size - got);
		if (r <= 0)
			break;
		got += r;
	}
	close(fd);
	if (!buf || got != (size_t)st.st_size || memcmp(buf, "\0asm", 4)) {
		set_error("%s: not a Wasm module%s", path, 0);
		free(buf);
		return NULL;
	}
	load_needed(buf, got, path, depth);
	int id;
	int r = wl_module_load(buf, got, 0, &id);
	free(buf);
	if (r) {
		set_error("%s: cannot load module: %s", path, -r);
		return NULL;
	}
	struct lib *l = calloc(1, sizeof *l);
	l->path = strdup(path);
	l->id = id;
	l->refs = 1;
	pthread_mutex_lock(&mu);
	l->next = libs;
	libs = l;
	pthread_mutex_unlock(&mu);
	return (void *)(uintptr_t)(id + 1);
}

void *dlopen(const char *path, int flags)
{
	(void)flags;
	if (!path)
		return (void *)(uintptr_t)0xffff0000;   /* the program itself (and every module) */
	return open_lib(path, 0);
}

/*
 * A statically linked program can define this table to let dlsym(RTLD_DEFAULT) find functions of its libraries
 * (recipes/firefox-native): {name, address}, ending with {0, 0}.
 */
extern const struct wl_dlsym { const char *name; void *addr; } __wl_dlsym_table[] __attribute__((weak));

static void *own_sym(const char *name)
{
	if (__wl_dlsym_table)
		for (const struct wl_dlsym *t = __wl_dlsym_table; t->name; t++)
			if (!strcmp(t->name, name))
				return t->addr;
	return NULL;
}

void *dlsym(void *handle, const char *name)
{
	int id = WL_MODULE_ANY;
	uintptr_t h = (uintptr_t)handle;
	if (h && h != 0xffff0000 && h != (uintptr_t)-1)  /* (RTLD_DEFAULT is 0, RTLD_NEXT is -1) */
		id = (int)h - 1;
	else if (own_sym(name))
		return own_sym(name);
	void *p = wl_module_sym(id, name);
	if (!p)
		set_error("undefined symbol: %s%s", name, 0);
	return p;
}

int dlclose(void *handle)
{
	pthread_mutex_lock(&mu);
	for (struct lib *l = libs; l; l = l->next)
		if ((uintptr_t)l->id + 1 == (uintptr_t)handle && l->refs > 0)
			l->refs--;
	pthread_mutex_unlock(&mu);
	return 0;
}

int dladdr(const void *addr, Dl_info *info)
{
	(void)addr; (void)info;
	return 0;
}

/*
 * musl's <dlfcn.h> redirects dlsym to this on 32-bit time64 targets. Without it a program gets musl's stub, which
 * finds nothing and brings a second dlerror into the link.
 */
void *__dlsym_time64(void *handle, const char *name)
{
	return dlsym(handle, name);
}
