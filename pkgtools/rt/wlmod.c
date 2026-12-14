/*
 * Loading Wasm modules into the running program (docs/JIT.md). The host (linux-worker.js) compiles and
 * instantiates them; this file decides where they go (memory, table indices) and keeps the log every thread
 * replays, because each thread has its own function table.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "wlmod.h"

extern int32_t __wl_module_info(const void *bytes, uint32_t len, void *out);
extern int32_t __wl_module_load(const void *bytes, uint32_t len, uint32_t memory_base, uint32_t table_base,
				uint32_t id);
extern int32_t __wl_module_lookup(uint32_t id, const char *name, uint32_t *addr);
extern int32_t __wl_module_bind(uint32_t id, const char *name, uint32_t index);
extern int32_t __wl_module_sync(void *log);
extern int32_t __wl_module_init(uint32_t id);

#define MAX_ENTRIES 8192
#define K_LOAD 1
#define K_BIND 2
#define K_GOTFUNC 3

/* Read by the host: the program exports it as __wl_modlog. Header of 16 words, then the entries. */
struct modlog {
	uint32_t lock, count, table_next, inited;
	uint32_t pad[12];
	uint32_t e[MAX_ENTRIES][6];
};
struct modlog __wl_modlog __attribute__((visibility("default")));

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t next_id = 1, next_local = 0x10000;

static uint32_t append(uint32_t kind, uint32_t id, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	uint32_t n = __wl_modlog.count;
	if (n >= MAX_ENTRIES)
		return 0;
	uint32_t *e = __wl_modlog.e[n];
	e[0] = kind; e[1] = id; e[2] = a; e[3] = b; e[4] = c; e[5] = d;
	__atomic_store_n(&__wl_modlog.count, n + 1, __ATOMIC_RELEASE);
	return 1;
}

void wl_module_sync(void)
{
	__wl_module_sync(&__wl_modlog);
}

/* A slot in the table for a function of the program or of a module that something takes the address of. */
static int gotfunc_slot(const char *name, uint32_t *index)
{
	for (uint32_t i = 0; i < __wl_modlog.count; i++) {
		uint32_t *e = __wl_modlog.e[i];
		if (e[0] == K_GOTFUNC && !strcmp((const char *)(uintptr_t)e[2], name)) {
			*index = e[3];
			return 0;
		}
	}
	char *copy = strdup(name);
	if (!copy)
		return -ENOMEM;
	*index = __wl_modlog.table_next++;
	if (!append(K_GOTFUNC, 0, (uint32_t)(uintptr_t)copy, *index, 0, 0))
		return -ENOMEM;
	return 0;
}

int wl_module_load(const void *bytes, size_t len, int flags, int *id_out)
{
	char info[20 + 8192];
	int r = __wl_module_info(bytes, len, info);
	if (r)
		return r;
	uint32_t *w = (uint32_t *)info;
	uint32_t memsize = w[0], memalign = 1u << w[1], tabsize = w[2], tabalign = 1u << w[3];
	int local = flags & WL_MODULE_LOCAL;

	pthread_mutex_lock(&mu);
	if (!__wl_modlog.inited) {
		__wl_modlog.table_next = w[4];
		__wl_modlog.inited = 1;
	}
	/* Slots for the functions it takes the address of. */
	for (const char *n = info + 20; *n; n += strlen(n) + 1) {
		uint32_t idx;
		if ((r = gotfunc_slot(n, &idx))) {
			pthread_mutex_unlock(&mu);
			return r;
		}
	}
	void *mem = NULL;
	if (memsize) {
		if (memalign < sizeof(void *)) memalign = sizeof(void *);
		mem = aligned_alloc(memalign, (memsize + memalign - 1) & ~(size_t)(memalign - 1));
		if (!mem) {
			pthread_mutex_unlock(&mu);
			return -ENOMEM;
		}
		memset(mem, 0, memsize);
	}
	uint32_t base = (__wl_modlog.table_next + tabalign - 1) & ~(tabalign - 1);
	__wl_modlog.table_next = base + tabsize;
	uint32_t id = local ? next_local++ : next_id++;
	void *copy = NULL;
	if (!local) {
		copy = malloc(len);
		if (copy)
			memcpy(copy, bytes, len);   /* (other threads read it as soon as the entry is logged) */
		if (!copy || !append(K_LOAD, id, (uint32_t)(uintptr_t)copy, len, (uint32_t)(uintptr_t)mem, base)) {
			free(copy);
			free(mem);
			pthread_mutex_unlock(&mu);
			return -ENOMEM;
		}
	}
	pthread_mutex_unlock(&mu);

	wl_module_sync();    /* the slots, and the module itself if it is not local */
	if (local)
		r = __wl_module_load(bytes, len, (uint32_t)(uintptr_t)mem, base, id);
	else
		r = __wl_module_init(id);
	if (r)
		return r;
	*id_out = id;
	return 0;
}

void *wl_module_sym(int id, const char *name)
{
	wl_module_sync();
	uint32_t addr = 0;
	int kind = __wl_module_lookup((uint32_t)id, name, &addr);
	if (kind < 0)
		return NULL;
	if (kind == 1 || addr)   /* a variable, or a function that is in the table already (every thread has it) */
		return (void *)(uintptr_t)addr;
	uint32_t idx;
	pthread_mutex_lock(&mu);
	if (id == WL_MODULE_ANY) {
		if (gotfunc_slot(name, &idx)) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
	} else if (id >= 0x10000) {
		idx = __wl_modlog.table_next++;
		__wl_module_bind(id, name, idx);
	} else {
		int found = 0;
		idx = 0;
		for (uint32_t i = 0; i < __wl_modlog.count && !found; i++) {
			uint32_t *e = __wl_modlog.e[i];
			if (e[0] == K_BIND && e[1] == (uint32_t)id && !strcmp((const char *)(uintptr_t)e[2], name)) {
				idx = e[3];
				found = 1;
			}
		}
		if (!found) {
			char *copy = strdup(name);
			idx = __wl_modlog.table_next++;
			if (!copy || !append(K_BIND, id, (uint32_t)(uintptr_t)copy, idx, 0, 0)) {
				pthread_mutex_unlock(&mu);
				return NULL;
			}
		}
	}
	pthread_mutex_unlock(&mu);
	wl_module_sync();
	return (void *)(uintptr_t)idx;
}
