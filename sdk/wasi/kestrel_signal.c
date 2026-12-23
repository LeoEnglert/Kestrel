/* The POSIX signal API over wasi-libc's emulated signal()/raise()
 * (KST-196). See sdk/wasi/include/signal.h for what it can and cannot do. */
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <time.h>

static struct sigaction acts[_NSIG];
static sigset_t mask;

static int bad(int sig) { return sig <= 0 || sig >= _NSIG; }

static void deliver(int sig)
{
    struct sigaction a = acts[sig];
    if (a.sa_flags & SA_RESETHAND) {
        acts[sig].sa_handler = SIG_DFL;
        signal(sig, SIG_DFL);
    } else {
        signal(sig, deliver); /* stays installed */
    }
    if (a.sa_flags & SA_SIGINFO) {
        siginfo_t si;
        memset(&si, 0, sizeof si);
        si.si_signo = sig;
        si.si_code = SI_USER;
        a.sa_sigaction(sig, &si, NULL);
    } else if (a.sa_handler != SIG_DFL && a.sa_handler != SIG_IGN) {
        a.sa_handler(sig);
    }
}

int sigaction(int sig, const struct sigaction *restrict act, struct sigaction *restrict old)
{
    if (bad(sig) || (act && (sig == SIGKILL || sig == SIGSTOP))) { errno = EINVAL; return -1; }
    if (old) *old = acts[sig];
    if (act) {
        acts[sig] = *act;
        if (act->sa_handler == SIG_DFL || act->sa_handler == SIG_IGN) signal(sig, act->sa_handler);
        else signal(sig, deliver);
    }
    return 0;
}

int sigemptyset(sigset_t *s) { memset(s, 0, sizeof *s); return 0; }
int sigfillset(sigset_t *s) { memset(s, 0xff, sizeof *s); return 0; }
#define WORD(sig) (((unsigned)(sig) - 1) / (8 * sizeof(unsigned long)))
#define BIT(sig) (1ul << (((unsigned)(sig) - 1) % (8 * sizeof(unsigned long))))
int sigaddset(sigset_t *s, int sig)
{
    if (bad(sig)) { errno = EINVAL; return -1; }
    s->__bits[WORD(sig)] |= BIT(sig);
    return 0;
}
int sigdelset(sigset_t *s, int sig)
{
    if (bad(sig)) { errno = EINVAL; return -1; }
    s->__bits[WORD(sig)] &= ~BIT(sig);
    return 0;
}
int sigismember(const sigset_t *s, int sig)
{
    if (bad(sig)) { errno = EINVAL; return -1; }
    return !!(s->__bits[WORD(sig)] & BIT(sig));
}

int sigprocmask(int how, const sigset_t *restrict set, sigset_t *restrict old)
{
    if (old) *old = mask;
    if (!set) return 0;
    for (size_t i = 0; i < sizeof mask.__bits / sizeof mask.__bits[0]; i++) {
        if (how == SIG_BLOCK) mask.__bits[i] |= set->__bits[i];
        else if (how == SIG_UNBLOCK) mask.__bits[i] &= ~set->__bits[i];
        else if (how == SIG_SETMASK) mask.__bits[i] = set->__bits[i];
        else { errno = EINVAL; return -1; }
    }
    return 0;
}
int pthread_sigmask(int how, const sigset_t *restrict set, sigset_t *restrict old)
{
    return sigprocmask(how, set, old) ? errno : 0;
}

int sigpending(sigset_t *s) { return sigemptyset(s); }

/* nothing can arrive asynchronously: a short sleep, then "interrupted" */
int sigsuspend(const sigset_t *m)
{
    (void)m;
    struct timespec ts = { 0, 10000000 };
    nanosleep(&ts, NULL);
    errno = EINTR;
    return -1;
}

int sigaltstack(const stack_t *restrict ss, stack_t *restrict old)
{
    (void)ss;
    if (old) { memset(old, 0, sizeof *old); old->ss_flags = SS_DISABLE; }
    return 0;
}

int siginterrupt(int sig, int flag)
{
    if (bad(sig)) { errno = EINVAL; return -1; }
    if (flag) acts[sig].sa_flags &= ~SA_RESTART;
    else acts[sig].sa_flags |= SA_RESTART;
    return 0;
}

/* kill: pids below 100 (0, this program's placeholder) -> raise, its
 * handlers run; a started program (kestrel_proc.c: handle + 100) ends for
 * the terminating signals; signal 0 checks that it still runs */
#ifndef K_IMPORT
#ifdef __kestrel_native__
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif
#endif
int k__poll_sig(int proc) K_IMPORT("kestrel.proc", "poll");
int k__kill_sig(int proc) K_IMPORT("kestrel.proc", "kill");
int kill(pid_t pid, int sig)
{
    if (sig < 0 || sig >= _NSIG) { errno = EINVAL; return -1; }
    if (pid >= 0 && pid < 100) return sig ? raise(sig) : 0;
    if (pid < 100 || pid >= 164 || k__poll_sig(pid - 100) != -11) { errno = ESRCH; return -1; } /* -EAGAIN: runs */
    if (sig == SIGTERM || sig == SIGKILL || sig == SIGINT || sig == SIGHUP || sig == SIGQUIT) k__kill_sig(pid - 100);
    return 0;
}

int killpg(pid_t pgrp, int sig) { return kill(pgrp, sig); }
