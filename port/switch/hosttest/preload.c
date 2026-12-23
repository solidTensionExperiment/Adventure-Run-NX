/* preload.c - two helpers for host runs, loaded with LD_PRELOAD (hosttest/README.md).
 *
 * WARP="factor:until": the process's clocks run `factor` times as fast until `until` seconds (in the run's
 * own time) and normally after that, so a run gets through the logos and the menus quickly. Everything in the
 * process sees the same clock: the VI timer, the input script, sleeps and timed waits.
 *
 * PROF="file[:from[:to]]": samples the thread named "Gfx Thread" (PROF_THREAD changes it) every
 * millisecond of its CPU time from `from` to `to` seconds and writes one address per line, as offsets into
 * the executable ("exe <hex>") or a library ("<name> <hex>").
 *
 *   gcc -shared -fPIC -O1 -o preload.so preload.c -ldl
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

static double factor = 1.0, until = 0.0;
static long long base[2];           /* real ns at start: 0 realtime, 1 monotonic */
static int ready;

static long long real_ns(clockid_t c) {
    struct timespec t;
    syscall(SYS_clock_gettime, c, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}
static int which(clockid_t c) {
    return c == CLOCK_REALTIME || c == CLOCK_REALTIME_COARSE ? 0
         : c == CLOCK_MONOTONIC || c == CLOCK_MONOTONIC_RAW || c == CLOCK_MONOTONIC_COARSE || c == CLOCK_BOOTTIME ? 1 : -1;
}
static void setup(void) {
    const char* w = getenv("WARP");
    base[0] = real_ns(CLOCK_REALTIME);
    base[1] = real_ns(CLOCK_MONOTONIC);
    if (w) sscanf(w, "%lf:%lf", &factor, &until);
    if (factor < 1.0) factor = 1.0;
    ready = 1;
}
static long long warp(long long real, int k) {
    double r = real - base[k], edge = until * 1e9 / factor;
    return base[k] + (long long)(r <= edge ? r * factor : until * 1e9 + (r - edge));
}
static long long unwarp(long long virt, int k) {
    double v = virt - base[k], edge = until * 1e9;
    return base[k] + (long long)(v <= edge ? v / factor : edge / factor + (v - edge));
}
static struct timespec ts_of(long long ns) {
    struct timespec t = {ns / 1000000000LL, ns % 1000000000LL};
    return t;
}
#define NS(t) ((t)->tv_sec * 1000000000LL + (t)->tv_nsec)

int clock_gettime(clockid_t c, struct timespec* t) {
    int k = which(c);
    if (!ready) setup();
    if (k < 0) return syscall(SYS_clock_gettime, c, t);
    *t = ts_of(warp(real_ns(k ? CLOCK_MONOTONIC : CLOCK_REALTIME), k));
    return 0;
}
int clock_nanosleep(clockid_t c, int flags, const struct timespec* want, struct timespec* left) {
    int k = which(c);
    if (k < 0) k = 1;
    struct timespec now;
    clock_gettime(k ? CLOCK_MONOTONIC : CLOCK_REALTIME, &now);
    struct timespec t = ts_of(unwarp(flags & TIMER_ABSTIME ? NS(want) : NS(&now) + NS(want), k));
    long r;
    do { r = syscall(SYS_clock_nanosleep, k ? CLOCK_MONOTONIC : CLOCK_REALTIME, TIMER_ABSTIME, &t, NULL); } while (r < 0 && errno == EINTR);
    return r < 0 ? errno : 0;
}
int nanosleep(const struct timespec* want, struct timespec* left) { return clock_nanosleep(CLOCK_MONOTONIC, 0, want, left); }
int usleep(useconds_t us) { struct timespec t = ts_of(us * 1000LL); return nanosleep(&t, NULL); }

int pthread_cond_clockwait(pthread_cond_t* c, pthread_mutex_t* m, clockid_t clock, const struct timespec* t) {
    static int (*real)(pthread_cond_t*, pthread_mutex_t*, clockid_t, const struct timespec*);
    if (!real) real = dlsym(RTLD_NEXT, "pthread_cond_clockwait");
    struct timespec u = ts_of(unwarp(NS(t), which(clock)));
    return real(c, m, clock, &u);
}
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t) {
    static int (*real)(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
    if (!real) real = dlvsym(RTLD_NEXT, "pthread_cond_timedwait", "GLIBC_2.3.2");
    struct timespec u = ts_of(unwarp(NS(t), 0));
    return real(c, m, &u);
}

int sem_timedwait(sem_t* s, const struct timespec* t) {
    static int (*real)(sem_t*, const struct timespec*);
    if (!real) real = dlsym(RTLD_NEXT, "sem_timedwait");
    struct timespec u = ts_of(unwarp(NS(t), 0));
    return real(s, &u);
}
int sem_clockwait(sem_t* s, clockid_t clock, const struct timespec* t) {
    static int (*real)(sem_t*, clockid_t, const struct timespec*);
    if (!real) real = dlsym(RTLD_NEXT, "sem_clockwait");
    struct timespec u = ts_of(unwarp(NS(t), which(clock)));
    return real(s, clock, &u);
}

/* ---- the sampler ---- */
#define MAX_SAMPLES 400000
static unsigned long* samples;
static volatile int nsamples;
static double prof_from = 0, prof_to = 1e9;
static char prof_file[512];

static void on_prof(int s, siginfo_t* si, void* uc) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double at = (NS(&t) - base[1]) / 1e9;
    if (at >= prof_from && at <= prof_to && nsamples < MAX_SAMPLES)
        samples[nsamples++] = ((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
}
static void write_samples(void) {
    FILE* f = fopen(prof_file, "w");
    for (int i = 0; f && i < nsamples; i++) {
        Dl_info d;
        if (dladdr((void*)samples[i], &d) && d.dli_fbase) {
            const char* n = strrchr(d.dli_fname, '/');
            n = n ? n + 1 : d.dli_fname;
            fprintf(f, "%s %lx\n", strstr(n, "bar_hosttest") ? "exe" : n, samples[i] - (unsigned long)d.dli_fbase);
        } else fprintf(f, "? %lx\n", samples[i]);
    }
    if (f) fclose(f);
}
static void* prof_thread(void* arg) {
    /* Reports a few seconds after `to`: the port ends with _exit(), which runs no destructors. */
    for (;;) {
        struct timespec t = {0, 200000000};
        syscall(SYS_nanosleep, &t, NULL);
        clock_gettime(CLOCK_MONOTONIC, &t);
        if ((NS(&t) - base[1]) / 1e9 > prof_to) { write_samples(); return NULL; }
    }
}
int prctl(int option, ...) {
    va_list args;
    va_start(args, option);
    const char* name = va_arg(args, const char*);   /* the runtime only names its threads */
    va_end(args);
    const char* p = getenv("PROF");
    const char* want = getenv("PROF_THREAD");
    if (!want) want = "Gfx Thread";
    if (p && !samples && option == PR_SET_NAME && strstr(name, want)) {
        samples = malloc(MAX_SAMPLES * sizeof *samples);
        sscanf(p, "%511[^:]:%lf:%lf", prof_file, &prof_from, &prof_to);
        struct sigaction a = {0};
        a.sa_sigaction = on_prof;
        a.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &a, NULL);
        struct sigevent e = {0};
        timer_t id;
        e.sigev_notify = SIGEV_THREAD_ID;
        e.sigev_signo = SIGPROF;
        e._sigev_un._tid = gettid();
        timer_create(CLOCK_THREAD_CPUTIME_ID, &e, &id);
        struct itimerspec i = {{0, 1000000}, {0, 1000000}};
        timer_settime(id, 0, &i, NULL);
        pthread_t w;
        pthread_create(&w, NULL, prof_thread, NULL);
    }
    return syscall(SYS_prctl, option, name, 0, 0, 0);
}
