/* clonetest MODE: how a vfork-style child behaves on Wasm Linux.
 * a: clone(fn, NULL, CLONE_VM|CLONE_VFORK|SIGCHLD) + execve (BusyBox hush)
 * b: same with an 8 KiB stack on the parent's stack (forkfd)
 * c: b plus CLONE_PIDFD (forkfd's system_vforkfd)
 * d: a with all signals blocked around clone and an SA_SIGINFO SIGCHLD handler (Qt)
 * e: a, child exits without exec
 * f: a with a plain (not SA_SIGINFO) SIGCHLD handler, no blocking
 * g: a with an SA_SIGINFO SIGCHLD handler, no blocking
 * h: no child: raise(SIGUSR1) with a plain handler
 * i: no child: SIGALRM handler, alarm(1), sleep(2)
 * j: no child: SIGALRM handler, alarm(1), busy loop (no syscall)
 * k: b, but the child uses 16 KiB of stack before exec (overflows the 8 KiB) */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef CLONE_PIDFD
#define CLONE_PIDFD 0x00001000
#endif

static char mode;
static volatile sig_atomic_t chld;

static void on_abrt(int s) { (void)s; static const char m[] = "clonetest: parent got SIGABRT\n"; write(2, m, sizeof m - 1); _exit(99); }
static void on_chld(int s, siginfo_t *i, void *u) { (void)s; (void)i; (void)u; chld++; }
static void on_plain(int s) { (void)s; chld++; }

static int deep(int n)
{
    volatile char buf[1024];
    buf[0] = (char)n;
    return n ? deep(n - 1) + buf[0] : buf[0];
}

static int child(void *arg)
{
    (void)arg;
    if (mode == 'k')
        deep(16);
    if (mode == 'd') {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
    }
    if (mode == 'e')
        _exit(7);
    char *argv[] = {"/bin/echo", "child ran", NULL};
    execve("/bin/echo", argv, environ);
    _exit(127);
}

int main(int argc, char **argv)
{
    mode = argc > 1 ? argv[1][0] : 'a';
    signal(SIGABRT, on_abrt);
    if (mode == 'h' || mode == 'i' || mode == 'j') {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_plain;
        sigaction(mode == 'h' ? SIGUSR1 : SIGALRM, &sa, NULL);
        printf("mode %c: handler installed\n", mode);
        fflush(stdout);
        if (mode == 'h') {
            raise(SIGUSR1);
        } else {
            alarm(1);
            if (mode == 'i') {
                sleep(2);
            } else {
                volatile unsigned long n = 0;
                while (!chld && n < 4000000000ul)
                    n++;
            }
        }
        printf("mode %c: after signal, handled %d\n", mode, (int)chld);
        return 0;
    }
    if (mode == 'f' || mode == 'g') {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        if (mode == 'f')
            sa.sa_handler = on_plain;
        else {
            sa.sa_sigaction = on_chld;
            sa.sa_flags = SA_SIGINFO;
        }
        sigaction(SIGCHLD, &sa, NULL);
    }
    if (mode == 'd') {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_chld;
        sa.sa_flags = SA_SIGINFO | SA_NOCLDSTOP;
        sigaction(SIGCHLD, &sa, NULL);
    }
    sigset_t all, old;
    sigfillset(&all);
    if (mode == 'd')
        sigprocmask(SIG_SETMASK, &all, &old);
    char stack[8192];
    int pidfd = -1;
    int flags = CLONE_VM | CLONE_VFORK | SIGCHLD;
    void *sp = NULL;
    if (mode == 'b' || mode == 'c' || mode == 'k')
        sp = stack + sizeof stack;
    if (mode == 'c')
        flags |= CLONE_PIDFD;
    pid_t pid = clone(child, sp, flags, NULL, &pidfd, NULL, NULL);
    int e = errno;
    if (mode == 'd')
        sigprocmask(SIG_SETMASK, &old, NULL);
    printf("mode %c: clone -> %d (%s) pidfd %d\n", mode, (int)pid, pid < 0 ? strerror(e) : "ok", pidfd);
    fflush(stdout);
    sleep(2);
    int st = 0;
    pid_t w = waitpid(pid, &st, 0);
    printf("mode %c: waitpid -> %d status 0x%x sigchld %d\n", mode, (int)w, st, (int)chld);
    return 0;
}
