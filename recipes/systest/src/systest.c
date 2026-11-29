/*
 * systest: checks the kernel features that desktop software (Wayland, Qt, KDE,
 * D-Bus) relies on. Every check runs in its own process with a time limit, so
 * one that hangs or crashes doesn't stop the others.
 *
 *   systest            run every check
 *   systest NAME...    run the named checks (in this process)
 *   systest -l         list the checks
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/shm.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
static const char *self;

#define FAIL(...) do { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); return 1; } while (0)
#define CHECK(cond, ...) do { if (!(cond)) FAIL(__VA_ARGS__); } while (0)
#define SYSERR(what) FAIL("%s: %s", what, strerror(errno))

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

/* Runs "self args..." and returns its exit status (or -1). */
static int run_self(char *const args[])
{
	char *argv[8] = { (char *)self };
	pid_t pid;
	int i, status;

	for (i = 0; args[i] && i < 6; i++)
		argv[i + 1] = args[i];
	argv[i + 1] = NULL;
	if (posix_spawn(&pid, self, NULL, NULL, argv, environ))
		return -1;
	if (waitpid(pid, &status, 0) != pid)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

/* ---------------------------------------------------------------- threads */

static __thread int tls_value = 7;
static atomic_int counter;

static void *thread_fn(void *arg)
{
	int id = (int)(intptr_t)arg, i;

	if (tls_value != 7)
		return (void *)1;
	tls_value = 100 + id;
	for (i = 0; i < 100000; i++)
		atomic_fetch_add(&counter, 1);
	sched_yield();
	return (void *)(intptr_t)(tls_value == 100 + id ? 0 : 2);
}

static int t_tls(void)
{
	CHECK(tls_value == 7, "initial value %d", tls_value);
	tls_value = 42;
	CHECK(tls_value == 42, "write lost");
	return 0;
}

static int t_threads(void)
{
	pthread_t t[4];
	int i;

	for (i = 0; i < 4; i++)
		if ((errno = pthread_create(&t[i], NULL, thread_fn, (void *)(intptr_t)i)))
			SYSERR("pthread_create");
	for (i = 0; i < 4; i++) {
		void *ret;

		if ((errno = pthread_join(t[i], &ret)))
			SYSERR("pthread_join");
		CHECK(ret == NULL, "thread %d: thread-local storage wrong (%ld)", i, (long)(intptr_t)ret);
	}
	CHECK(atomic_load(&counter) == 400000, "counter %d, expected 400000", atomic_load(&counter));
	CHECK(tls_value == 7, "main thread's thread-local changed to %d", tls_value);
	return 0;
}

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int queue[16], qhead, qtail, consumed_sum;

static void *consumer(void *arg)
{
	int got = 0;

	(void)arg;
	pthread_mutex_lock(&mutex);
	while (got < 1000) {
		while (qhead == qtail)
			pthread_cond_wait(&cond, &mutex);
		consumed_sum += queue[qtail++ % 16];
		got++;
		pthread_cond_broadcast(&cond);
	}
	pthread_mutex_unlock(&mutex);
	return NULL;
}

static int t_mutex_cond(void)
{
	pthread_t t;
	int i;

	if ((errno = pthread_create(&t, NULL, consumer, NULL)))
		SYSERR("pthread_create");
	for (i = 1; i <= 1000; i++) {
		pthread_mutex_lock(&mutex);
		while (qhead - qtail == 16)
			pthread_cond_wait(&cond, &mutex);
		queue[qhead++ % 16] = i;
		pthread_cond_broadcast(&cond);
		pthread_mutex_unlock(&mutex);
	}
	pthread_join(t, NULL);
	CHECK(consumed_sum == 500500, "sum %d, expected 500500", consumed_sum);
	return 0;
}

static void *short_fn(void *arg)
{
	return arg;
}

static int t_many_threads(void)
{
	double t0 = now_ms();
	int i;

	for (i = 0; i < 100; i++) {
		pthread_t t;
		void *ret;

		if ((errno = pthread_create(&t, NULL, short_fn, (void *)(intptr_t)i)))
			FAIL("thread %d: pthread_create: %s", i, strerror(errno));
		pthread_join(t, &ret);
		CHECK(ret == (void *)(intptr_t)i, "thread %d returned %p", i, ret);
	}
	printf("(100 threads in %.0f ms) ", now_ms() - t0);
	return 0;
}

static void *timed_waiter(void *arg)
{
	struct timespec ts;
	pthread_condattr_t ca;
	pthread_cond_t c;
	pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	int ret;

	(void)arg;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&c, &ca);
	clock_gettime(CLOCK_MONOTONIC, &ts);
	ts.tv_nsec += 100 * 1000000;
	if (ts.tv_nsec >= 1000000000) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000;
	}
	pthread_mutex_lock(&m);
	ret = pthread_cond_timedwait(&c, &m, &ts);
	pthread_mutex_unlock(&m);
	return (void *)(intptr_t)ret;
}

static int t_cond_timeout(void)
{
	pthread_t t;
	void *ret;
	double t0 = now_ms(), took;

	if ((errno = pthread_create(&t, NULL, timed_waiter, NULL)))
		SYSERR("pthread_create");
	pthread_join(t, &ret);
	took = now_ms() - t0;
	CHECK((intptr_t)ret == ETIMEDOUT, "timedwait returned %ld", (long)(intptr_t)ret);
	CHECK(took >= 90 && took < 2000, "100 ms timeout took %.0f ms", took);
	return 0;
}

/* Many threads alive at once (a desktop session runs 100+). */
static pthread_barrier_t barrier;

static void *barrier_fn(void *arg)
{
	(void)arg;
	pthread_barrier_wait(&barrier);
	return NULL;
}

static int t_concurrent_threads(void)
{
	static pthread_t t[1000];
	const char *env = getenv("SYSTEST_THREADS");
	int N = env ? atoi(env) : 120;
	double t0 = now_ms();
	int i;

	if (N < 1 || N > 1000)
		N = 120;

	pthread_barrier_init(&barrier, NULL, N + 1);
	for (i = 0; i < N; i++) {
		pthread_attr_t attr;

		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, 64 * 1024);
		errno = pthread_create(&t[i], &attr, barrier_fn, NULL);
		pthread_attr_destroy(&attr);
		if (errno)
			FAIL("only %d threads could run at once: %s", i, strerror(errno));
		if (getenv("SYSTEST_VERBOSE") && (i + 1) % 10 == 0)
			fprintf(stderr, "  %d threads, %.0f ms\n", i + 1, now_ms() - t0);
	}
	pthread_barrier_wait(&barrier);
	for (i = 0; i < N; i++)
		pthread_join(t[i], NULL);
	printf("(%d threads at once, %.0f ms) ", N, now_ms() - t0);
	return 0;
}

/* Detached threads free their own stack when they end (Qt's Wayland event
 * thread does); threads created after that must still work. */
static atomic_int detached_done;

static void *detached_fn(void *arg)
{
	(void)arg;
	atomic_fetch_add(&detached_done, 1);
	return NULL;
}

static void *plain_fn(void *arg)
{
	return arg;
}

static int t_detached(void)
{
	pthread_attr_t attr;
	pthread_t t;
	void *ret;
	int i;

	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	for (i = 0; i < 8; i++)
		if ((errno = pthread_create(&t, &attr, detached_fn, NULL)))
			SYSERR("pthread_create (detached)");
	for (i = 0; i < 500 && atomic_load(&detached_done) < 8; i++)
		usleep(10000);
	CHECK(atomic_load(&detached_done) == 8, "only %d of 8 detached threads ran", atomic_load(&detached_done));
	usleep(100000);
	for (i = 0; i < 4; i++) {
		if ((errno = pthread_create(&t, NULL, plain_fn, (void *)(intptr_t)(i + 1))))
			SYSERR("pthread_create after detached threads ended");
		if ((errno = pthread_join(t, &ret)))
			SYSERR("pthread_join");
		CHECK(ret == (void *)(intptr_t)(i + 1), "thread returned %p", ret);
	}
	return 0;
}

static int t_thread_name(void)
{
	char name[16] = { 0 };

	if ((errno = pthread_setname_np(pthread_self(), "qt-worker")))
		SYSERR("pthread_setname_np");
	if (prctl(PR_GET_NAME, name) < 0)
		SYSERR("prctl(PR_GET_NAME)");
	CHECK(!strcmp(name, "qt-worker"), "name is '%s'", name);
	return 0;
}

static int t_cpus(void)
{
	cpu_set_t set;
	long n = sysconf(_SC_NPROCESSORS_ONLN);

	CHECK(n >= 1, "sysconf(_SC_NPROCESSORS_ONLN) = %ld", n);
	if (sched_getaffinity(0, sizeof(set), &set))
		SYSERR("sched_getaffinity");
	printf("(%ld CPUs, %d in affinity mask) ", n, CPU_COUNT(&set));
	return 0;
}

/* Constructors must run after libc is set up (malloc, environ), like on any Linux. */
static char *ctor_alloc;
static int ctor_saw_environ;

__attribute__((constructor)) static void systest_constructor(void)
{
	ctor_alloc = malloc(100000);
	if (ctor_alloc)
		strcpy(ctor_alloc, "constructed");
	ctor_saw_environ = getenv("PATH") != NULL;
}

static int t_constructors(void)
{
	CHECK(ctor_alloc && !strcmp(ctor_alloc, "constructed"), "malloc() in a constructor failed");
	CHECK(ctor_saw_environ, "constructors ran before libc set up the environment");
	return 0;
}

/* ------------------------------------------------------- shared memory */

#define SHM_SIZE (1 << 20)

static int t_memfd(void)
{
	int fd = memfd_create("systest", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	unsigned char *p, buf[4];

	if (fd < 0)
		SYSERR("memfd_create");
	if (ftruncate(fd, SHM_SIZE))
		SYSERR("ftruncate");
	p = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap(MAP_SHARED)");
	memcpy(p + 4096, "abcd", 4);
	if (pread(fd, buf, 4, 4096) != 4)
		SYSERR("pread");
	CHECK(!memcmp(buf, "abcd", 4), "file doesn't see writes to the mapping");
	if (pwrite(fd, "wxyz", 4, 8192) != 4)
		SYSERR("pwrite");
	CHECK(!memcmp(p + 8192, "wxyz", 4), "mapping doesn't see writes to the file");
	munmap(p, SHM_SIZE);
	return 0;
}

static int t_memfd_seals(void)
{
	int fd = memfd_create("systest", MFD_CLOEXEC | MFD_ALLOW_SEALING);

	if (fd < 0)
		SYSERR("memfd_create");
	if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) < 0)
		SYSERR("F_ADD_SEALS");
	CHECK(fcntl(fd, F_GET_SEALS) & F_SEAL_SHRINK, "seal not set");
	return 0;
}

/* Child: map the fd shared and fill it with a pattern. */
static int child_fill(int fd, unsigned char value)
{
	unsigned char *p = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

	if (p == MAP_FAILED)
		return 2;
	memset(p, value, SHM_SIZE);
	munmap(p, SHM_SIZE);
	return 0;
}

static int t_shm_processes(void)
{
	int fd = memfd_create("systest", 0);   /* inherited by the child */
	unsigned char *p;
	char fdarg[16];
	int i, st;

	if (fd < 0)
		SYSERR("memfd_create");
	if (ftruncate(fd, SHM_SIZE))
		SYSERR("ftruncate");
	p = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap");
	memset(p, 0, SHM_SIZE);
	snprintf(fdarg, sizeof(fdarg), "%d", fd);
	st = run_self((char *[]){ "--child-fill", fdarg, NULL });
	CHECK(st == 0, "child exited with %d", st);
	for (i = 0; i < SHM_SIZE; i += 4096)
		CHECK(p[i] == 0x5a, "byte %d is %#x, the child's writes are not visible", i, p[i]);
	return 0;
}

static int send_fd(int sock, int fd)
{
	char data = 'F';
	struct iovec iov = { &data, 1 };
	union { char buf[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } u;
	struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = u.buf, .msg_controllen = sizeof(u.buf) };
	struct cmsghdr *c = CMSG_FIRSTHDR(&msg);

	c->cmsg_level = SOL_SOCKET;
	c->cmsg_type = SCM_RIGHTS;
	c->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(c), &fd, sizeof(int));
	return sendmsg(sock, &msg, 0) == 1 ? 0 : -1;
}

static int recv_fd(int sock)
{
	char data;
	struct iovec iov = { &data, 1 };
	union { char buf[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } u;
	struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = u.buf, .msg_controllen = sizeof(u.buf) };
	struct cmsghdr *c;
	int fd;

	if (recvmsg(sock, &msg, 0) != 1)
		return -1;
	c = CMSG_FIRSTHDR(&msg);
	if (!c || c->cmsg_type != SCM_RIGHTS)
		return -1;
	memcpy(&fd, CMSG_DATA(c), sizeof(int));
	return fd;
}

/* Child: receive a memfd over the socket, fill it, answer. (What a Wayland compositor does.) */
static int child_scm(int sock)
{
	int fd = recv_fd(sock);

	if (fd < 0)
		return 3;
	if (child_fill(fd, 0xa5))
		return 4;
	return write(sock, "K", 1) == 1 ? 0 : 5;
}

static int t_shm_over_socket(void)
{
	int sv[2], fd, i;
	unsigned char *p;
	char arg[16], ack;
	pid_t pid;
	char *argv[4];

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv))
		SYSERR("socketpair");
	fd = memfd_create("wl_shm", MFD_CLOEXEC);
	if (fd < 0)
		SYSERR("memfd_create");
	if (ftruncate(fd, SHM_SIZE))
		SYSERR("ftruncate");
	p = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap");
	snprintf(arg, sizeof(arg), "%d", sv[1]);
	argv[0] = (char *)self;
	argv[1] = "--child-scm";
	argv[2] = arg;
	argv[3] = NULL;
	if (posix_spawn(&pid, self, NULL, NULL, argv, environ))
		SYSERR("posix_spawn");
	close(sv[1]);
	if (send_fd(sv[0], fd))
		SYSERR("sendmsg(SCM_RIGHTS)");
	if (read(sv[0], &ack, 1) != 1)
		FAIL("no answer from the child");
	waitpid(pid, NULL, 0);
	for (i = 0; i < SHM_SIZE; i += 4096)
		CHECK(p[i] == 0xa5, "byte %d is %#x after the child wrote through the passed fd", i, p[i]);
	return 0;
}

static int t_shm_grow(void)
{
	int fd = memfd_create("grow", MFD_CLOEXEC);
	unsigned char *p;

	if (fd < 0)
		SYSERR("memfd_create");
	if (ftruncate(fd, 65536))
		SYSERR("ftruncate");
	p = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap");
	memset(p, 0x11, 65536);
	munmap(p, 65536);
	if (ftruncate(fd, 4 * 65536))
		SYSERR("ftruncate (grow)");
	p = mmap(NULL, 4 * 65536, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap after growing");
	CHECK(p[100] == 0x11, "old contents lost after growing");
	p[3 * 65536] = 0x22;
	{
		unsigned char b;

		if (pread(fd, &b, 1, 3 * 65536) != 1)
			SYSERR("pread");
		CHECK(b == 0x22, "grown part of the mapping is not shared with the file");
	}
	return 0;
}

/* A file written with write() and then mapped shared (fontconfig caches, Qt's QFile::map). */
static int t_map_written(void)
{
	const char *path = "/tmp/systest.map";
	char chunk[1000];
	unsigned char *p;
	int fd, i;

	fd = open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
	if (fd < 0)
		SYSERR("open");
	for (i = 0; i < 300; i++) {
		memset(chunk, i & 0xff, sizeof(chunk));
		if (write(fd, chunk, sizeof(chunk)) != sizeof(chunk))
			SYSERR("write");
	}
	p = mmap(NULL, 300000, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap(MAP_SHARED) of a written file");
	for (i = 0; i < 300; i++)
		CHECK(p[i * 1000] == (i & 0xff) && p[i * 1000 + 999] == (i & 0xff), "content wrong at %d", i * 1000);
	munmap(p, 300000);
	close(fd);
	unlink(path);
	return 0;
}

static int t_shm_open(void)
{
	int fd = shm_open("/systest", O_RDWR | O_CREAT | O_EXCL, 0600);
	void *p;

	if (fd < 0)
		SYSERR("shm_open (/dev/shm)");
	shm_unlink("/systest");
	if (ftruncate(fd, 65536))
		SYSERR("ftruncate");
	p = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED)
		SYSERR("mmap");
	return 0;
}

static int t_sysv_shm(void)
{
	int id = shmget(IPC_PRIVATE, 65536, IPC_CREAT | 0600);
	char *p;

	if (id < 0)
		SYSERR("shmget");
	p = shmat(id, NULL, 0);
	if (p == (void *)-1)
		SYSERR("shmat");
	p[0] = 1;
	shmdt(p);
	shmctl(id, IPC_RMID, NULL);
	return 0;
}

static int t_mmap_big(void)
{
	size_t size = 64 << 20;
	char *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED)
		SYSERR("mmap 64 MiB");
	p[0] = 1;
	p[size - 1] = 2;
	CHECK(!munmap(p, size), "munmap: %s", strerror(errno));
	return 0;
}

static int t_mremap(void)
{
	char *p = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	char *q;

	if (p == MAP_FAILED)
		SYSERR("mmap");
	p[0] = 'x';
	q = mremap(p, 1 << 20, 4 << 20, MREMAP_MAYMOVE);
	if (q == MAP_FAILED)
		SYSERR("mremap grow");
	CHECK(q[0] == 'x', "contents lost");
	return 0;
}

static int t_realloc(void)
{
	char *p = malloc(1 << 20);
	int i;

	for (i = 0; i < 6; i++) {
		p = realloc(p, (size_t)(1 << 20) << i);
		CHECK(p != NULL, "realloc to %d MiB failed", 1 << i);
		p[((size_t)(1 << 20) << i) - 1] = 1;
	}
	free(p);
	return 0;
}

/* --------------------------------------------------------------- sockets */

static int t_unix_socket(void)
{
	const char *path = "/tmp/systest.sock";
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	char buf[8] = { 0 };
	int s, c, st;
	pid_t pid;
	char *argv[] = { (char *)self, "--child-connect", (char *)path, NULL };

	strcpy(addr.sun_path, path);
	unlink(path);
	s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0)
		SYSERR("socket(AF_UNIX)");
	if (bind(s, (struct sockaddr *)&addr, sizeof(addr)))
		SYSERR("bind");
	if (listen(s, 4))
		SYSERR("listen");
	if (posix_spawn(&pid, self, NULL, NULL, argv, environ))
		SYSERR("posix_spawn");
	c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0)
		SYSERR("accept4");
	if (read(c, buf, 2) != 2)
		SYSERR("read");
	CHECK(!strcmp(buf, "hi"), "got '%s'", buf);
	{
		struct ucred cred;
		socklen_t len = sizeof(cred);

		if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &len))
			SYSERR("SO_PEERCRED");
		CHECK(cred.pid == pid, "peer pid %d, expected %d", cred.pid, pid);
	}
	if (write(c, "ok", 2) != 2)
		SYSERR("write");
	waitpid(pid, &st, 0);
	CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "client failed (%d)", st);
	unlink(path);
	return 0;
}

static int child_connect(const char *path)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	char buf[4] = { 0 };
	int s = socket(AF_UNIX, SOCK_STREAM, 0);

	strcpy(addr.sun_path, path);
	if (s < 0 || connect(s, (struct sockaddr *)&addr, sizeof(addr)))
		return 2;
	if (write(s, "hi", 2) != 2 || read(s, buf, 2) != 2 || strcmp(buf, "ok"))
		return 3;
	return 0;
}

static int t_scm_rights(void)
{
	int sv[2], p[2], fd;
	char c = 0;

	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv))
		SYSERR("socketpair(SOCK_SEQPACKET)");
	if (pipe(p))
		SYSERR("pipe");
	if (send_fd(sv[0], p[1]))
		SYSERR("sendmsg");
	fd = recv_fd(sv[1]);
	CHECK(fd >= 0, "recvmsg: no fd");
	if (write(fd, "Z", 1) != 1)
		SYSERR("write to passed fd");
	if (read(p[0], &c, 1) != 1 || c != 'Z')
		FAIL("pipe didn't get the byte");
	return 0;
}

static int t_tcp_loopback(void)
{
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	socklen_t len = sizeof(addr);
	char buf[4] = { 0 };
	int s, c, a;

	s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0)
		SYSERR("socket");
	if (bind(s, (struct sockaddr *)&addr, sizeof(addr)))
		SYSERR("bind 127.0.0.1");
	if (listen(s, 1) || getsockname(s, (struct sockaddr *)&addr, &len))
		SYSERR("listen");
	c = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (connect(c, (struct sockaddr *)&addr, sizeof(addr)))
		SYSERR("connect to 127.0.0.1 (is lo up?)");
	a = accept(s, NULL, NULL);
	if (a < 0)
		SYSERR("accept");
	if (write(c, "tcp", 3) != 3 || read(a, buf, 3) != 3)
		SYSERR("write/read");
	CHECK(!strcmp(buf, "tcp"), "got '%s'", buf);
	return 0;
}

static int t_inet(void)
{
	int s = socket(AF_INET, SOCK_STREAM, 0);

	if (s < 0)
		SYSERR("socket(AF_INET)");
	close(s);
	return 0;
}

/* -------------------------------------------------- event-loop syscalls */

static int t_epoll(void)
{
	int ep = epoll_create1(EPOLL_CLOEXEC), efd, p[2], n;
	struct epoll_event ev, out[4];
	uint64_t one = 1;

	if (ep < 0)
		SYSERR("epoll_create1");
	efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (efd < 0)
		SYSERR("eventfd");
	if (pipe2(p, O_CLOEXEC | O_NONBLOCK))
		SYSERR("pipe2");
	ev.events = EPOLLIN;
	ev.data.u32 = 1;
	if (epoll_ctl(ep, EPOLL_CTL_ADD, efd, &ev))
		SYSERR("epoll_ctl eventfd");
	ev.data.u32 = 2;
	if (epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev))
		SYSERR("epoll_ctl pipe");
	n = epoll_wait(ep, out, 4, 50);
	CHECK(n == 0, "epoll_wait with nothing ready returned %d", n);
	if (write(efd, &one, 8) != 8)
		SYSERR("eventfd write");
	if (write(p[1], "x", 1) != 1)
		SYSERR("pipe write");
	n = epoll_wait(ep, out, 4, 1000);
	CHECK(n == 2, "epoll_wait returned %d, expected 2", n);
	return 0;
}

static int t_timerfd(void)
{
	int fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
	struct itimerspec its = { .it_value = { 0, 50 * 1000000 }, .it_interval = { 0, 20 * 1000000 } };
	struct pollfd pfd;
	uint64_t ticks;
	double t0 = now_ms(), took;

	if (fd < 0)
		SYSERR("timerfd_create");
	if (timerfd_settime(fd, 0, &its, NULL))
		SYSERR("timerfd_settime");
	pfd.fd = fd;
	pfd.events = POLLIN;
	CHECK(poll(&pfd, 1, 2000) == 1, "timer never fired");
	took = now_ms() - t0;
	if (read(fd, &ticks, 8) != 8)
		SYSERR("read");
	CHECK(took >= 45 && took < 1000, "50 ms timer fired after %.0f ms", took);
	usleep(100 * 1000);
	if (read(fd, &ticks, 8) != 8)
		SYSERR("read");
	CHECK(ticks >= 3, "periodic timer: %llu ticks in 100 ms", (unsigned long long)ticks);
	return 0;
}

static int t_signalfd(void)
{
	sigset_t set;
	struct signalfd_siginfo si;
	int fd;

	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	if (sigprocmask(SIG_BLOCK, &set, NULL))
		SYSERR("sigprocmask");
	fd = signalfd(-1, &set, SFD_CLOEXEC);
	if (fd < 0)
		SYSERR("signalfd");
	kill(getpid(), SIGUSR1);
	if (read(fd, &si, sizeof(si)) != sizeof(si))
		SYSERR("read");
	CHECK(si.ssi_signo == SIGUSR1, "got signal %u", si.ssi_signo);
	return 0;
}

static volatile sig_atomic_t got_usr2;
static void on_usr2(int sig)
{
	(void)sig;
	got_usr2 = 1;
}

static int t_signal_handler(void)
{
	struct sigaction sa = { .sa_handler = on_usr2 };

	sigaction(SIGUSR2, &sa, NULL);
	kill(getpid(), SIGUSR2);
	CHECK(got_usr2, "handler didn't run");
	return 0;
}

static int t_inotify(void)
{
	int fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK), wd, f;
	char buf[512];
	struct pollfd pfd;

	if (fd < 0)
		SYSERR("inotify_init1");
	mkdir("/tmp/systest-watch", 0700);
	wd = inotify_add_watch(fd, "/tmp/systest-watch", IN_CREATE | IN_MODIFY);
	if (wd < 0)
		SYSERR("inotify_add_watch");
	f = open("/tmp/systest-watch/file", O_CREAT | O_WRONLY | O_TRUNC, 0600);
	close(f);
	pfd.fd = fd;
	pfd.events = POLLIN;
	CHECK(poll(&pfd, 1, 1000) == 1, "no inotify event");
	CHECK(read(fd, buf, sizeof(buf)) > 0, "read: %s", strerror(errno));
	unlink("/tmp/systest-watch/file");
	rmdir("/tmp/systest-watch");
	return 0;
}

static int t_flock(void)
{
	const char *path = "/tmp/systest.lock";
	int a = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	int b = open(path, O_RDWR | O_CLOEXEC);
	struct flock fl = { .l_type = F_WRLCK, .l_whence = SEEK_SET };

	if (a < 0 || b < 0)
		SYSERR("open");
	if (flock(a, LOCK_EX | LOCK_NB))
		SYSERR("flock");
	CHECK(flock(b, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK,
	      "second flock should fail with EWOULDBLOCK (%s)", strerror(errno));
	if (fcntl(a, F_SETLK, &fl))
		SYSERR("fcntl(F_SETLK)");
	unlink(path);
	return 0;
}

static int t_getrandom(void)
{
	unsigned char buf[32] = { 0 };
	int i, nonzero = 0;

	if (getrandom(buf, sizeof(buf), 0) != sizeof(buf))
		SYSERR("getrandom");
	for (i = 0; i < 32; i++)
		nonzero += buf[i] != 0;
	CHECK(nonzero > 16, "random bytes look wrong");
	return 0;
}

static int t_clocks(void)
{
	struct timespec a, b;
	double t0;

	if (clock_gettime(CLOCK_BOOTTIME, &a))
		SYSERR("CLOCK_BOOTTIME");
	if (clock_gettime(CLOCK_MONOTONIC_COARSE, &a))
		SYSERR("CLOCK_MONOTONIC_COARSE");
	if (clock_gettime(CLOCK_REALTIME, &b))
		SYSERR("CLOCK_REALTIME");
	CHECK(b.tv_sec > 1700000000, "wall clock says %lld", (long long)b.tv_sec);
	t0 = now_ms();
	usleep(20000);
	CHECK(now_ms() - t0 >= 19, "usleep(20 ms) took %.1f ms", now_ms() - t0);
	return 0;
}

static int t_spawn(void)
{
	int st = run_self((char *[]){ "--child-exit", NULL });

	CHECK(st == 42, "child exit status %d, expected 42", st);
	return 0;
}

static int t_rlimit(void)
{
	struct rlimit rl;

	if (getrlimit(RLIMIT_NOFILE, &rl))
		SYSERR("getrlimit");
	if (setrlimit(RLIMIT_NOFILE, &rl))
		SYSERR("setrlimit");
	printf("(%llu open files allowed) ", (unsigned long long)rl.rlim_cur);
	return 0;
}

static int t_dlopen(void)
{
	void *h = dlopen("libc.so", RTLD_NOW);

	CHECK(h != NULL, "dlopen: %s", dlerror());
	return 0;
}

static int t_devices(void)
{
	const char *nodes[] = { "/dev/null", "/dev/zero", "/dev/urandom", "/dev/tty", "/dev/ptmx", NULL };
	struct stat st;
	int i;

	for (i = 0; nodes[i]; i++)
		CHECK(!stat(nodes[i], &st) && S_ISCHR(st.st_mode), "%s missing or not a device", nodes[i]);
	CHECK(!stat("/dev/pts", &st) && S_ISDIR(st.st_mode), "/dev/pts missing");
	CHECK(!stat("/dev/shm", &st) && S_ISDIR(st.st_mode), "/dev/shm missing");
	return 0;
}

/* ------------------------------------------------------------- runner */

/* note: why a failure is acceptable for now (not counted as a failure). */
static const struct test {
	const char *name, *what;
	int (*fn)(void);
	const char *note;
} tests[] = {
	{ "tls", "thread-local storage", t_tls },
	{ "constructors", "constructors run after libc is set up", t_constructors },
	{ "threads", "pthread_create/join, 4 threads, atomics", t_threads },
	{ "mutex", "mutex + condition variable (futex)", t_mutex_cond },
	{ "many-threads", "100 threads one after another", t_many_threads },
	{ "detached", "detached threads end, then new threads still start", t_detached },
	{ "cond-timeout", "pthread_cond_timedwait on CLOCK_MONOTONIC", t_cond_timeout },
	{ "threads-120", "120 threads alive at once (SYSTEST_THREADS=n to change)", t_concurrent_threads },
	{ "thread-name", "pthread_setname_np / prctl", t_thread_name },
	{ "cpus", "CPU count, sched_getaffinity", t_cpus },
	{ "memfd", "memfd_create + mmap(MAP_SHARED)", t_memfd },
	{ "memfd-seals", "memfd sealing (F_ADD_SEALS)", t_memfd_seals,
	  "optional: sealing isn't supported without shmem; Wayland and Mesa ignore it" },
	{ "shm-processes", "shared mapping seen by another process", t_shm_processes },
	{ "shm-socket", "memfd passed over a socket, then shared (wl_shm)", t_shm_over_socket },
	{ "shm-grow", "growing a shared file and mapping it again", t_shm_grow },
	{ "map-written", "shared mapping of a file written with write()", t_map_written },
	{ "shm-open", "shm_open (/dev/shm)", t_shm_open },
	{ "sysv-shm", "System V shared memory", t_sysv_shm },
	{ "mmap-big", "64 MiB anonymous mapping", t_mmap_big },
	{ "mremap", "mremap growing a mapping", t_mremap },
	{ "realloc", "realloc up to 32 MiB", t_realloc },
	{ "unix-socket", "AF_UNIX socket: bind/listen/accept/connect, SO_PEERCRED", t_unix_socket },
	{ "scm-rights", "passing an fd over a socket (SCM_RIGHTS)", t_scm_rights },
	{ "inet", "AF_INET sockets", t_inet },
	{ "tcp-loopback", "TCP over 127.0.0.1", t_tcp_loopback },
	{ "epoll", "epoll + eventfd + pipe2", t_epoll },
	{ "timerfd", "timerfd one-shot + periodic", t_timerfd },
	{ "signalfd", "signalfd", t_signalfd },
	{ "signal", "signal handler", t_signal_handler },
	{ "inotify", "inotify", t_inotify },
	{ "flock", "flock + fcntl locks", t_flock },
	{ "getrandom", "getrandom", t_getrandom },
	{ "clocks", "clocks + sleeping", t_clocks },
	{ "spawn", "posix_spawn + waitpid", t_spawn },
	{ "rlimit", "getrlimit/setrlimit", t_rlimit },
	{ "dlopen", "dlopen (shared libraries)", t_dlopen,
	  "later: real shared libraries get their own milestone; Qt is linked statically" },
	{ "devices", "/dev/null, zero, urandom, tty, ptmx, pts, shm", t_devices },
};
#define NTESTS (int)(sizeof(tests) / sizeof(tests[0]))

static int run_one(const struct test *t)
{
	int ret;

	fflush(stdout);
	ret = t->fn();
	fflush(stdout);
	return ret;
}

/*
 * A child started by run_isolated() exits with this when its test passed. A
 * plain 0 would also come from a process that ended early - say a thread that
 * took itself for the last one and called exit(0) - and pass by mistake.
 */
#define ISOLATED_PASS 42

/* Runs a test in a child process with a time limit; the child prints why it failed. */
static int run_isolated(const struct test *t, int seconds)
{
	char *argv[] = { (char *)self, "--isolated", (char *)t->name, NULL };
	double deadline = now_ms() + seconds * 1000.0;
	pid_t pid;
	int status;

	fflush(stdout);
	if (posix_spawn(&pid, self, NULL, NULL, argv, environ)) {
		printf("cannot start: %s\n", strerror(errno));
		return 1;
	}
	while (waitpid(pid, &status, WNOHANG) == 0) {
		if (now_ms() > deadline) {
			kill(pid, SIGKILL);
			waitpid(pid, &status, 0);
			printf("timed out after %d s\n", seconds);
			return 1;
		}
		usleep(10000);
	}
	if (WIFSIGNALED(status)) {
		printf("crashed (signal %d)\n", WTERMSIG(status));
		return 1;
	}
	if (WEXITSTATUS(status) == 0) {
		printf("process ended before the test finished (exit 0)\n");
		return 1;
	}
	return WEXITSTATUS(status) != ISOLATED_PASS;
}

int main(int argc, char **argv)
{
	int i, j, failed = 0, known = 0;

	self = argv[0][0] == '/' ? argv[0] : "/usr/bin/systest";
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (argc == 3 && !strcmp(argv[1], "--child-fill"))
		return child_fill(atoi(argv[2]), 0x5a);
	if (argc == 3 && !strcmp(argv[1], "--child-scm"))
		return child_scm(atoi(argv[2]));
	if (argc == 3 && !strcmp(argv[1], "--child-connect"))
		return child_connect(argv[2]);
	if (argc == 2 && !strcmp(argv[1], "--child-exit"))
		return 42;
	if (argc == 2 && !strcmp(argv[1], "-l")) {
		for (i = 0; i < NTESTS; i++)
			printf("%-14s %s\n", tests[i].name, tests[i].what);
		return 0;
	}

	if (argc == 3 && !strcmp(argv[1], "--isolated")) {
		for (i = 0; i < NTESTS && strcmp(tests[i].name, argv[2]); i++)
			;
		if (i == NTESTS)
			return 2;
		return run_one(&tests[i]) ? 1 : ISOLATED_PASS;
	}

	if (argc > 1) {
		/* Named tests, in this process. Output: the failure reason, or "ok". */
		for (j = 1; j < argc; j++) {
			for (i = 0; i < NTESTS && strcmp(tests[i].name, argv[j]); i++)
				;
			if (i == NTESTS) {
				fprintf(stderr, "systest: no test '%s' (systest -l lists them)\n", argv[j]);
				return 2;
			}
			failed |= run_one(&tests[i]);
		}
		/* Only printed when every named test returned: a quiet exit 0 means
		 * the process ended early. */
		if (!failed)
			printf("ok\n");
		return failed;
	}

	for (i = 0; i < NTESTS; i++) {
		printf("%-14s ", tests[i].name);
		if (run_isolated(&tests[i], 20)) {
			if (tests[i].note) {
				printf("               (%s)\n", tests[i].note);
				known++;
			} else {
				failed++;
			}
		} else {
			printf("PASS\n");
		}
	}
	printf("systest: %d of %d checks pass", NTESTS - failed - known, NTESTS);
	if (known)
		printf(", %d known gap%s", known, known > 1 ? "s" : "");
	printf(failed ? ", %d FAILED\n" : "\n", failed);
	return failed != 0;
}
