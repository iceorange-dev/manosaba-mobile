// host/plat.h on Linux / Android
#include "plat.h"
#include "dm.h"
#include <asm/sigcontext.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <mach/mach_time.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/xattr.h>
#include <ucontext.h>
#include <unistd.h>

uint64_t dm_mach_ticks(void);
uint64_t dm_mach_ticks(void) { return mach_absolute_time(); }   // for the assembly (runtime/asm.h MACH_TICKS)

// ---------- Memory ----------
size_t dm_page_size(void) { return (size_t)getpagesize(); }
int dm_mem_read(void *dst, uint64_t src, size_t n) {   // (of this very process: an unmapped page fails the call instead of faulting)
    struct iovec to = {dst, n}, from = {(void *)(uintptr_t)src, n}; return process_vm_readv(getpid(), &to, 1, &from, 1, 0) == (ssize_t)n;
}
void *dm_reserve_at(uint64_t at, uint64_t size) {
    void *p = mmap((void *)(uintptr_t)at, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0); return p == MAP_FAILED ? NULL : p;
}
int dm_mem_region(uint64_t *at, uint64_t *size, int *readable) {
    FILE *f = fopen("/proc/self/maps", "re"); if (!f) return 0;
    char line[512]; unsigned long long lo, hi; char can_read; bool found = false;
    while (!found && fgets(line, sizeof line, f)) found = sscanf(line, "%llx-%llx %c", &lo, &hi, &can_read) == 3 && hi > *at;
    fclose(f); if (!found) return 0;
    *at = lo; *size = hi - lo; *readable = can_read == 'r'; return 1;
}
void dm_thread_stack(uint64_t *lo, uint64_t *hi) {
    pthread_attr_t a; void *base = NULL; size_t size = 0; uint8_t b;
    if (!pthread_getattr_np(pthread_self(), &a)) { pthread_attr_getstack(&a, &base, &size); pthread_attr_destroy(&a); }
    *lo = (uint64_t)(uintptr_t)base; *hi = *lo + size;
    while (*lo < *hi && !dm_mem_read(&b, *lo, 1)) *lo += dm_page_size();   // past bionic's guard page: Unity's collector reads the whole range
}
uint64_t dm_footprint(void) { return 0; }

// ---------- Files. The host's attributes live in Linux's "user." namespace; the others are the system's ----------
static const char *user_name(const char *name, char b[256]) { snprintf(b, 256, "user.%s", name); return b; }
ssize_t dm_xattr_get(const char *path, const char *name, void *buf, size_t n) { char b[256]; return lgetxattr(path, user_name(name, b), buf, n); }
int dm_xattr_set(const char *path, const char *name, const void *v, size_t n) { char b[256]; return lsetxattr(path, user_name(name, b), v, n, 0); }
int dm_xattr_remove(const char *path, const char *name) { char b[256]; return !lremovexattr(path, user_name(name, b)) || errno == ENODATA ? 0 : -1; }
static int copy_xattrs(const char *src, const char *dst) {
    char names[4096], value[4096]; ssize_t n = llistxattr(src, names, sizeof names); if (n < 0) return errno == ENOTSUP ? 0 : -1;
    for (const char *name = names; name < names + n; name += strlen(name) + 1) {
        if (strncmp(name, "user.", 5)) continue;
        ssize_t k = lgetxattr(src, name, value, sizeof value); if (k < 0 || lsetxattr(dst, name, value, (size_t)k, 0)) return -1;
    }
    return 0;
}
static int copy_file(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY | O_CLOEXEC), out = in < 0 ? -1 : open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode & 07777); char buf[1 << 16]; ssize_t n = -1;
    while (out >= 0 && (n = read(in, buf, sizeof buf)) > 0) if (write(out, buf, (size_t)n) != n) { n = -1; break; }   // (a short write: the disk is full)
    int why = errno; if (in >= 0) close(in);
    if (out >= 0 && close(out)) n = -1;
    errno = why; return n ? -1 : copy_xattrs(src, dst);
}
int dm_clone_tree(const char *src, const char *dst) {
    struct stat st; if (lstat(src, &st)) return -1;
    if (!S_ISDIR(st.st_mode)) return copy_file(src, dst, st.st_mode);
    DIR *d = mkdir(dst, st.st_mode & 07777) ? NULL : opendir(src); if (!d) return -1;
    int r = 0; char from[PATH_MAX], to[PATH_MAX];
    for (struct dirent *e; !r && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        bool fits = snprintf(from, sizeof from, "%s/%s", src, e->d_name) < PATH_MAX && snprintf(to, sizeof to, "%s/%s", dst, e->d_name) < PATH_MAX;
        r = fits ? dm_clone_tree(from, to) : (errno = ENAMETOOLONG, -1);
    }
    int why = errno; closedir(d); errno = why; return r ? r : copy_xattrs(src, dst);
}
int dm_rename_swap(const char *a, const char *b) { return (int)syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, 2 /* RENAME_EXCHANGE */); }
int dm_fd_path(int fd, char *out, size_t n) {
    char link[64]; snprintf(link, sizeof link, "/proc/self/fd/%d", fd); ssize_t k = readlink(link, out, n - 1); if (k <= 0 || *out != '/') return -1;
    out[k] = 0; return 0;
}

// ---------- Time and signals ----------
struct dm_sem_s { sem_t s; };
dm_sem dm_sem_new(void) { dm_sem s = malloc(sizeof *s); if (!s || sem_init(&s->s, 0, 0)) die("cannot make a semaphore"); return s; }
void dm_sem_post(dm_sem s) { sem_post(&s->s); }
int dm_sem_wait(dm_sem s, int64_t ns) {
    struct timespec t = {INT_MAX, 0}; if (ns >= 0) { uint64_t at = mach_absolute_time() + (uint64_t)ns; t = (struct timespec){(time_t)(at / 1000000000), (long)(at % 1000000000)}; }
    while (sem_clockwait(&s->s, CLOCK_MONOTONIC, &t)) if (errno != EINTR) return 0;
    return 1;
}
void dm_sem_free(dm_sem s) { sem_destroy(&s->s); free(s); }
typedef struct { unsigned ms; void (*fn)(void); } later;
static void *later_main(void *p) { later l = *(later *)p; free(p); usleep(l.ms * 1000); l.fn(); return NULL; }
void dm_after_ms(unsigned ms, void (*fn)(void)) {
    later *l = malloc(sizeof *l); pthread_t th; if (!l) return;
    *l = (later){ms, fn}; if (pthread_create(&th, NULL, later_main, l)) free(l); else pthread_detach(th);
}
static int g_signal_pipe[2]; static void (*g_on_signal)(void);   // (one is asked for: SIGTERM)
static void signal_seen(int sig) { int was = errno; (void)!write(g_signal_pipe[1], "", 1); errno = was; }
static void *signal_main(void *unused) { char c; while (read(g_signal_pipe[0], &c, 1) == 1) g_on_signal(); return NULL; }
void dm_on_signal(int sig, void (*fn)(void)) {
    pthread_t th; g_on_signal = fn; if (pipe2(g_signal_pipe, O_CLOEXEC) || pthread_create(&th, NULL, signal_main, NULL)) return;
    pthread_detach(th); struct sigaction sa = {.sa_handler = signal_seen, .sa_flags = SA_RESTART}; sigaction(sig, &sa, NULL);
}
void dm_attr_interactive(pthread_attr_t *a) {}   // an app has no real-time class and declares no deadline here
void dm_self_interactive(void) {}
uint32_t dm_self_qos(void) { return 0; }
int dm_self_deadline(uint64_t period_ns, uint64_t comp_ns) { return 0; }

// ---------- Threads ----------
// A handle is the thread's record. Suspending sends a real-time signal, whose handler (on the thread's signal stack) stores the registers and waits on a
// futex until the thread is resumed. Suspensions count, as Mach's do
#define SIG_STOP (SIGRTMIN + 5)
typedef struct record { pid_t tid; pthread_t pt; _Atomic int count, stopped, go; int refs; bool dead; dm_regs r; struct record *next; } record;   // refs, dead: under g_mu
static __thread record *t_record;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; static record *g_records; static pthread_key_t g_key;
static void futex_wait(_Atomic int *a, int while_it_is, const struct timespec *at_most) { syscall(SYS_futex, a, FUTEX_WAIT, while_it_is, at_most, NULL, 0); }
static void futex_wake(_Atomic int *a) { syscall(SYS_futex, a, FUTEX_WAKE, INT_MAX, NULL, NULL, 0); }

static void store_registers(dm_regs *r, const mcontext_t *m) {
    for (int i = 0; i < 29; i++) r->x[i] = m->regs[i];
    r->fp = m->regs[29]; r->lr = m->regs[30]; r->sp = m->sp; r->pc = m->pc; r->cpsr = (uint32_t)m->pstate; r->has_v = 0;
    const struct _aarch64_ctx *h = (const void *)m->__reserved;
    while (h->magic && h->magic != FPSIMD_MAGIC) h = (const void *)((const uint8_t *)h + h->size);
    if (!h->magic) return;
    const struct fpsimd_context *f = (const void *)h; memcpy(r->v, f->vregs, sizeof r->v); r->fpsr = f->fpsr; r->fpcr = f->fpcr; r->has_v = 1;
}
static void on_stop(int sig, siginfo_t *info, void *context) {
    record *r = t_record; int was = errno; if (!r) return;   // (the thread is ending)
    store_registers(&r->r, &((const ucontext_t *)context)->uc_mcontext);
    atomic_store(&r->stopped, 1); futex_wake(&r->stopped);
    while (!atomic_load(&r->go)) futex_wait(&r->go, 0, NULL);
    atomic_store(&r->go, 0); atomic_store(&r->stopped, 0); futex_wake(&r->stopped); errno = was;
}
static void on_exit_of_thread(void *p) {   // its tid may be another thread's soon; a record somebody holds stays, dead
    record *r = p; pthread_mutex_lock(&g_mu);
    record **at = &g_records; while (*at != r) at = &(*at)->next;
    *at = r->next; r->dead = true; if (!r->refs) free(r);
    pthread_mutex_unlock(&g_mu); t_record = NULL;
}
static void threads_init(void) {
    struct sigaction sa = {.sa_sigaction = on_stop, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART};
    if (sigaction(SIG_STOP, &sa, NULL) || pthread_key_create(&g_key, on_exit_of_thread)) die("cannot install the thread stop handler");
}
dm_hthread_t dm_hthread_self(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, threads_init);
    if (t_record) return (dm_hthread_t)t_record;
    record *r = calloc(1, sizeof *r); if (!r) die("no memory for a thread's record");
    r->tid = gettid(); r->pt = pthread_self(); pthread_setspecific(g_key, r);
    pthread_mutex_lock(&g_mu); r->next = g_records; g_records = r; pthread_mutex_unlock(&g_mu);
    t_record = r; return (dm_hthread_t)r;
}
static bool alive(const record *r, int sig) { return !syscall(SYS_tgkill, getpid(), r->tid, sig); }
int dm_hthread_suspend(dm_hthread_t h) {
    record *r = (record *)h; const struct timespec a_little = {0, 10000000};
    if (!r || r == t_record || r->dead) return -1;
    if (atomic_fetch_add(&r->count, 1)) return 0;
    bool sent = alive(r, SIG_STOP); while (sent && !atomic_load(&r->stopped)) { futex_wait(&r->stopped, 0, &a_little); sent = alive(r, 0); }
    if (!sent) atomic_fetch_sub(&r->count, 1);
    return sent ? 0 : -1;
}
int dm_hthread_resume(dm_hthread_t h) {
    record *r = (record *)h; if (!r || !atomic_load(&r->count)) return -1;
    if (atomic_fetch_sub(&r->count, 1) > 1) return 0;
    atomic_store(&r->go, 1); futex_wake(&r->go);
    while (atomic_load(&r->stopped)) futex_wait(&r->stopped, 1, NULL);   // out of the handler before it can be stopped again
    return 0;
}
int dm_hthread_regs(dm_hthread_t h, dm_regs *out, int with_v) {
    const record *r = (const record *)h; if (!r || !atomic_load(&r->stopped)) return -1;
    *out = r->r; return 0;
}
int64_t dm_hthread_cpu_us(dm_hthread_t h) {
    clockid_t c; struct timespec t; if (!h || pthread_getcpuclockid(((const record *)h)->pt, &c) || clock_gettime(c, &t)) return -1;
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
int dm_hthreads_all(dm_hthread_t *out, int max) {
    int n = 0; pthread_mutex_lock(&g_mu);
    for (record *r = g_records; r && n < max; r = r->next) { r->refs++; out[n++] = (dm_hthread_t)r; }
    pthread_mutex_unlock(&g_mu); return n;
}
void dm_hthreads_release(dm_hthread_t *h, int n) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < n; i++) { record *r = (record *)h[i]; if (!--r->refs && r->dead) free(r); }
    pthread_mutex_unlock(&g_mu);
}
