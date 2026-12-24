// The crash report, the page fault hooks, and the watch that ends a test run. The unit tests of the graphics layer link this file without the services.
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <time.h>
#include <unistd.h>
#include "dm.h"
#include "plat.h"
#include "uc.h"

// ---------- The report's first part ----------
// The crashing thread may hold any lock, the allocator's among them (a guest stack overflow inside malloc did): no stdio, no allocation, no dladdr
// here, only a buffer on the stack and write(2)
typedef struct { char b[512]; size_t n; } report;
static void flush(report *r) { if (write(2, r->b, r->n) < 0) {} r->n = 0; }
static void put(report *r, const char *t) { for (; *t; t++) { if (r->n == sizeof r->b) flush(r); r->b[r->n++] = *t; } }
static void put_number(report *r, uint64_t v, unsigned base) {
    char t[24], *p = t + sizeof t; *--p = 0;
    do *--p = "0123456789abcdef"[v % base]; while (v /= base);
    if (base == 16) put(r, "0x");
    put(r, p);
}
#ifdef __linux__
static uint64_t hex(const char **p) {
    uint64_t v = 0;
    for (;; (*p)++) {
        if (**p >= '0' && **p <= '9') v = v << 4 | (uint64_t)(**p - '0');
        else if (**p >= 'a' && **p <= 'f') v = v << 4 | (uint64_t)(**p - 'a' + 10);
        else return v;
    }
}
// A line of /proc/self/maps, "lo-hi perms offset dev inode path": when it holds a, its library and the offset in that file
static bool put_mapping(report *r, const char *line, uint64_t a) {
    const char *p = line; uint64_t lo = hex(&p), hi = (p++, hex(&p));
    const char *path = strchr(line, '/');
    if (a < lo || a >= hi || !path) return false;
    p += strspn(p, " "); p += strcspn(p, " "); p += strspn(p, " ");
    put(r, strrchr(path, '/') + 1); put(r, "+"); put_number(r, a - lo + hex(&p), 16);
    return true;
}
static bool put_library(report *r, uint64_t a) {
    char buf[4096], line[512]; size_t n = 0; ssize_t got; bool found = false;
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    while (!found && (got = read(fd, buf, sizeof buf)) > 0) for (ssize_t i = 0; i < got && !found; i++) {
        if (buf[i] != '\n') { if (n < sizeof line - 1) line[n++] = buf[i]; continue; }
        line[n] = 0; n = 0; found = put_mapping(r, line, a);
    }
    close(fd); return found;
}
#else
static bool put_library(report *r, uint64_t a) { (void)r; (void)a; return false; }   // (the second part has the names)
#endif
static void put_address(report *r, const char *before, uint64_t a) {
    put(r, before);
    const module_t *m = module_of((const void *)a);
    if (m) { put(r, m->name); put(r, "+"); put_number(r, a - (uint64_t)m->base, 16); }
    else if (!put_library(r, a)) put_number(r, a, 16);
}
// The return addresses up the frame records; read without a fault, as x29 may be corrupt
static void walk(uint64_t fp, void (*each)(void *, uint64_t), void *ctx) {
    int jumps = 0;
    for (int i = 0; i < 32 && fp && !(fp & 7); i++) {
        uint64_t frame[2]; if (!dm_mem_read(frame, fp, sizeof frame)) return;
        each(ctx, frame[1]);
        if (!dm_fp_step_ok(fp, frame[0], &jumps)) return;
        fp = frame[0];
    }
}
static void put_frame(void *r, uint64_t a) { put_address(r, " ", a); }
static void write_report(int sig, const siginfo_t *si, ucontext_t *uc) {
    report r = {.n = 0};
    put(&r, "[dm] CRASH signal "); put_number(&r, (uint64_t)sig, 10);
    put_address(&r, " address ", (uint64_t)si->si_addr); put_address(&r, " pc ", UC_PC(uc)); put_address(&r, " lr ", UC_LR(uc)); put(&r, " sp ");
    put_number(&r, UC_SP(uc), 16);
    for (int i = 0; i < 29; i++) { put(&r, i % 6 ? " x" : "\nx"); put_number(&r, (uint64_t)i, 10); put(&r, "="); put_number(&r, UC_X(uc, i), 16); }
    put(&r, "\n[dm] backtrace:"); flush(&r);
    walk(UC_FP(uc), put_frame, &r);
    put(&r, "\n"); flush(&r);
}

// ---------- The second part: names and the other threads, with locks ----------
static void print_frame(void *unused, uint64_t a) {
    (void)unused; Dl_info di; const module_t *m = module_of((const void *)a);
    if (m) fprintf(stderr, " %s+%#llx", m->name, (unsigned long long)(a - (uint64_t)m->base));
    else if (dladdr((void *)a, &di) && di.dli_sname) fprintf(stderr, " %s+%#llx", di.dli_sname, (unsigned long long)(a - (uint64_t)di.dli_saddr));
    else fprintf(stderr, " %#llx", (unsigned long long)a);
}
void dm_backtrace(uint64_t fp) { fprintf(stderr, "[dm] bt:"); walk(fp, print_frame, NULL); fputc('\n', stderr); }

static void (*g_threads)(void), (*g_graphics)(void);
void crash_set_dump_hook(void (*fn)(void)) { g_threads = fn; }
void crash_set_wait_dump(void (*fn)(void)) { g_graphics = fn; }

// ---------- Page fault hooks: before any report ----------
enum { MAX_HOOK = 4 };
static int (*g_fault[MAX_HOOK])(void *addr, int is_write, void *uc); static int g_nfault;
static void (*g_write_prep)(void *addr, size_t len);
void dm_fault_hook_register(int (*fn)(void *addr, int is_write, void *uc)) {
    if (g_nfault == MAX_HOOK) die("too many fault hooks");
    g_fault[g_nfault++] = fn;
}
void dm_guest_write_prep_register(void (*fn)(void *addr, size_t len)) { g_write_prep = fn; }
void dm_guest_write_prepare(void *addr, size_t len) { if (g_write_prep) g_write_prep(addr, len); }

static volatile sig_atomic_t g_signal;
static void give_up(int sig) { (void)sig; _exit(128 + g_signal); }   // the second part waits for a lock the crashing thread holds
static void on_crash(int sig, siginfo_t *si, void *context) {
    ucontext_t *uc = context;
    if (sig == SIGSEGV || sig == SIGBUS)
        for (int i = 0; i < g_nfault; i++) if (g_fault[i](si->si_addr, uc_esr(uc) >> 6 & 1, uc)) return;
    write_report(sig, si, uc);
    g_signal = sig; signal(SIGALRM, give_up); alarm(3);   // (before Android's "not responding" at 5 s)
    fprintf(stderr, "[dm] in"); print_frame(NULL, UC_PC(uc)); print_frame(NULL, UC_LR(uc)); fputc('\n', stderr);
    dm_backtrace(UC_FP(uc));
    if (g_threads) g_threads();
    _exit(128 + sig);
}
// The signal stack is per thread, so that a stack overflow can be reported; freed when the thread exits
static pthread_key_t g_altstack; static pthread_once_t g_altstack_once = PTHREAD_ONCE_INIT;
static void altstack_free(void *p) { stack_t off = {.ss_flags = SS_DISABLE}; sigaltstack(&off, NULL); free(p); }
static void altstack_key(void) { if (pthread_key_create(&g_altstack, altstack_free)) die("cannot create the signal stacks' key"); }
void crash_thread_init(void) {
    pthread_once(&g_altstack_once, altstack_key);
    if (pthread_getspecific(g_altstack)) return;
    stack_t ss = {.ss_sp = malloc(65536), .ss_size = 65536}; sigaltstack(&ss, NULL);
    pthread_setspecific(g_altstack, ss.ss_sp);
}
void crash_install(void) {
    crash_thread_init();
    struct sigaction sa = {.sa_sigaction = on_crash, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    const int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP};
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++) sigaction(signals[i], &sa, NULL);
}

// ---------- The watch of a test run (DM_WATCH) ----------
enum { STUCK_S = 15, WATCH_EXIT = 128 + SIGALRM };   // (the exit code the test scripts expect)
static _Atomic uint64_t g_frame_ns;
static uint64_t clock_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
void crash_watch_frame(void) { atomic_store(&g_frame_ns, clock_ns()); }
static void *watch(void *seconds) {
    for (uint64_t end = clock_ns() + (uint64_t)(uintptr_t)seconds * 1000000000ull;; usleep(250000)) {
        uint64_t last = atomic_load(&g_frame_ns), now = clock_ns();   // (in this order: a frame in between must not come out later than now)
        if (now >= end) { LOG("the run's time is up"); _exit(WATCH_EXIT); }
        if (guest_clock_frozen_for(1)) { crash_watch_frame(); continue; }   // no frames in the background
        if (now - last < STUCK_S * 1000000000ull) continue;
        LOG("[red] no frame for %d s: the run is stuck", STUCK_S);
        if (g_threads) g_threads();
        if (g_graphics) g_graphics();
        _exit(WATCH_EXIT);
    }
}
void crash_watch_start(unsigned seconds) {
    crash_watch_frame();
    pthread_t t; if (pthread_create(&t, NULL, watch, (void *)(uintptr_t)seconds)) die("cannot start the watch");
    pthread_detach(t);
}
