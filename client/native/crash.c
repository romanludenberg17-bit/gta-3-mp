/*
 * Crash reporter: on SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT writes
 * <dir>/gta3mp_crash.txt (signal, fault address, pc/lr resolved to
 * library+offset/symbol, last GTA3MP stage), then hands the signal to the
 * previous handler (debuggerd / tombstone) so the system behaves as before.
 * The Java side shows the file on the next start.
 */
#ifndef __ANDROID__
#define _GNU_SOURCE
#endif
#include "crash.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

volatile const char *g_stage = "start";

static char g_path[512];
/* public copy the user can open with a file manager (Android/data is hidden on 11+) */
static const char *PUBLIC_PATH = "/storage/emulated/0/Download/gta3mp_crash.txt";
static int g_fds[2];
static struct sigaction g_old[32];
static const int SIGS[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
static volatile int g_in_handler;

static void wr1(int fd, const char *s)
{
    size_t n = strlen(s);
    while (n) {
        ssize_t k = write(fd, s, n);
        if (k <= 0)
            return;
        s += k;
        n -= (size_t)k;
    }
}

/* write to every open report file */
static void wr(int unused, const char *s)
{
    (void)unused;
    for (int i = 0; i < 2; i++)
        if (g_fds[i] >= 0)
            wr1(g_fds[i], s);
}

static void wr_addr(int fd, const char *label, uintptr_t a)
{
    char line[400];
    Dl_info di;
    if (a && dladdr((void *)a, &di) && di.dli_fname) {
        const char *base = strrchr(di.dli_fname, '/');
        base = base ? base + 1 : di.dli_fname;
        if (di.dli_sname)
            snprintf(line, sizeof line, "%s 0x%lx  %s+0x%lx  (%s+0x%lx)\n", label, (unsigned long)a,
                     base, (unsigned long)(a - (uintptr_t)di.dli_fbase), di.dli_sname,
                     (unsigned long)(a - (uintptr_t)di.dli_saddr));
        else
            snprintf(line, sizeof line, "%s 0x%lx  %s+0x%lx\n", label, (unsigned long)a, base,
                     (unsigned long)(a - (uintptr_t)di.dli_fbase));
    } else {
        snprintf(line, sizeof line, "%s 0x%lx\n", label, (unsigned long)a);
    }
    wr(fd, line);
}

static void handler(int sig, siginfo_t *si, void *uc_)
{
    if (!g_in_handler && g_path[0]) {
        g_in_handler = 1;
        g_fds[0] = open(g_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        g_fds[1] = open(PUBLIC_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int fd = 0;
        if (g_fds[0] >= 0 || g_fds[1] >= 0) {
            char line[256];
            snprintf(line, sizeof line,
                     "GTA3MP %s native crash\nsignal %d (%s) code %d\nfault addr 0x%lx\nstage: %s\n",
                     GTA3MP_VERSION_STR, sig, sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS"
                     : sig == SIGABRT ? "SIGABRT" : sig == SIGILL ? "SIGILL" : "SIGFPE",
                     si ? si->si_code : 0, si ? (unsigned long)si->si_addr : 0UL,
                     g_stage ? (const char *)g_stage : "?");
            wr(fd, line);
#if defined(__aarch64__)
            ucontext_t *uc = (ucontext_t *)uc_;
            if (uc) {
                wr_addr(fd, "pc", (uintptr_t)uc->uc_mcontext.pc);
                wr_addr(fd, "lr", (uintptr_t)uc->uc_mcontext.regs[30]);
                /* a few return addresses found on the stack (heuristic backtrace) */
                uintptr_t *sp = (uintptr_t *)uc->uc_mcontext.sp;
                int shown = 0;
                for (int i = 0; i < 256 && shown < 12; i++) {
                    Dl_info di;
                    uintptr_t v = sp[i];
                    if (v > 0x10000 && dladdr((void *)v, &di) && di.dli_fname &&
                        (strstr(di.dli_fname, "libR1") || strstr(di.dli_fname, "libgta3mp"))) {
                        wr_addr(fd, "  stack", v);
                        shown++;
                    }
                }
            }
#else
            (void)uc_;
#endif
            for (int i = 0; i < 2; i++)
                if (g_fds[i] >= 0)
                    close(g_fds[i]);
        }
    }
    /* chain to the previous handler (normally debuggerd) */
    int idx = sig & 31;
    sigaction(sig, &g_old[idx], NULL);
    if (sig == SIGABRT)
        raise(sig);
    /* returning re-executes the faulting instruction with the old handler */
}

void crash_set_dir(const char *dir)
{
    snprintf(g_path, sizeof g_path, "%s/gta3mp_crash.txt", dir);
}

void crash_init(const char *dir)
{
    static int done;
    crash_set_dir(dir);
    if (done)
        return;
    done = 1;
    /* alternate stack so stack overflows are reported too */
    static char altstack[64 * 1024];
    stack_t ss = {.ss_sp = altstack, .ss_size = sizeof altstack, .ss_flags = 0};
    sigaltstack(&ss, NULL);
    for (size_t i = 0; i < sizeof SIGS / sizeof *SIGS; i++) {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = handler;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGS[i], &sa, &g_old[SIGS[i] & 31]);
    }
}
