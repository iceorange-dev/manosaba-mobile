// Threads and synchronization of the Horizon kernel. Each guest thread is a host pthread running on the guest stack the SDK gives it; the SDK's
// nn::os runs as it is, only the kernel under it is the host's. Semantics: Atmosphère's mesosphere (KThread, KConditionVariable, KAddressArbiter,
// KSynchronizationObject). Every wait hangs on one lock, G, with one condition variable a thread.
#include "hle_local.h"
#include "plat.h"
#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

enum {
    SVC_CREATE_THREAD = 0x08, SVC_START_THREAD, SVC_EXIT_THREAD, SVC_SLEEP_THREAD, SVC_GET_THREAD_PRIORITY, SVC_SET_THREAD_PRIORITY,
    SVC_GET_THREAD_CORE_MASK, SVC_SET_THREAD_CORE_MASK, SVC_GET_CURRENT_PROCESSOR, SVC_SIGNAL_EVENT, SVC_CLEAR_EVENT, SVC_CLOSE_HANDLE = 0x16,
    SVC_RESET_SIGNAL, SVC_WAIT_SYNCHRONIZATION, SVC_CANCEL_SYNCHRONIZATION, SVC_ARBITRATE_LOCK, SVC_ARBITRATE_UNLOCK, SVC_WAIT_KEY, SVC_SIGNAL_KEY,
    SVC_GET_THREAD_ID = 0x25, SVC_SET_THREAD_ACTIVITY = 0x32, SVC_GET_THREAD_CONTEXT, SVC_WAIT_FOR_ADDRESS, SVC_SIGNAL_TO_ADDRESS,
    SVC_CREATE_EVENT = 0x45,
};
#define HAS_WAITERS 0x40000000u        // in a lock word, beside the owner's handle
#define CURRENT_THREAD 0xFFFF8000u
enum { PROCESS_CORE = 0, PROCESS_CORES = 7, MAIN_PRIORITY = 44 };   // main.npdm: the main thread's core, the cores the process may use

typedef enum { WAIT_NONE, WAIT_LOCK, WAIT_KEY, WAIT_ADDRESS, WAIT_OBJECTS } wait_kind;
typedef struct {
    wait_kind kind;
    uint64_t order;                    // at equal priority the first to come is the first woken
    union {
        struct { uint64_t word; uint32_t tag; } lock;
        struct { uint64_t key, word; uint32_t tag; } condition;
        uint64_t address;
        struct { const uint32_t *handles; int count; } objects;
    };
} wait_state;

typedef enum { STOP_NONE, STOP_IN_SVC, STOP_SUSPENDED } stop_kind;   // how a paused thread was stopped
typedef struct thread {
    struct thread *next, *next_waiting;
    uint32_t handle;
    uint64_t id, entry, arg, stack_top, cores;
    int priority, ideal_core, core;
    bool started, exited, closed, cancelled;
    pthread_t pthread;
    pthread_cond_t wake;
    wait_state wait;
    bool woken;
    int64_t result;                    // of the wait
    struct { uint64_t began, ended, svc; } nap;   // the current run of short sleeps
    uint64_t svc_count;
    dm_hthread_t host;
    uint64_t slots, host_stack_top;    // its slot block (slots.h); the top of the stack its host calls run on (hstack.S)
    uint64_t *svc_regs, svc_pc;
    _Atomic bool in_svc, pause, parked;
    stop_kind stopped;
} thread;
typedef struct { bool signaled; int ends; } event;

static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER;
static thread *g_threads, *g_waiting;
static uint64_t g_created, g_wait_order;
static pthread_key_t g_self;

static thread *self_or_null(void) { return g_self ? pthread_getspecific(g_self) : NULL; }
static thread *self(void) {
    thread *t = self_or_null();
    if (!t) die("a kernel call of a guest thread from a host thread");
    return t;
}

// ---------- Handles (holding G) ----------
typedef enum { OBJECT_NONE, OBJECT_THREAD, OBJECT_EVENT_READ, OBJECT_EVENT_WRITE } object_kind;
typedef struct { object_kind kind; union { thread *thread; event *event; }; } object;
enum { MAX_HANDLES = 4096, HANDLE_BASE = 0x1000 };
static object g_object[MAX_HANDLES];

static uint32_t handle_new(object o) {
    for (uint32_t i = 1; i < MAX_HANDLES; i++)
        if (g_object[i].kind == OBJECT_NONE) { g_object[i] = o; return HANDLE_BASE + i; }
    die("handle table full");
}
static object *object_of(uint32_t handle) {   // (an unknown handle: the entry of OBJECT_NONE)
    uint32_t i = handle - HANDLE_BASE;
    return &g_object[i < MAX_HANDLES ? i : 0];
}
static thread *thread_of(uint32_t handle) {
    if (handle == CURRENT_THREAD) return self_or_null();
    object *o = object_of(handle);
    return o->kind == OBJECT_THREAD ? o->thread : NULL;
}

// ---------- Waits (holding G) ----------
static uint64_t wait_target(const wait_state *w) {   // what a thread that wakes others looks for
    switch (w->kind) {
    case WAIT_LOCK: return w->lock.word;
    case WAIT_KEY: return w->condition.key;
    case WAIT_ADDRESS: return w->address;
    case WAIT_NONE: case WAIT_OBJECTS: return 0;
    }
}
static thread *first_waiter(wait_kind kind, uint64_t target, int *count) {   // the kernel's order: by priority, then as they came
    thread *best = NULL;
    *count = 0;
    for (thread *t = g_waiting; t; t = t->next_waiting) {
        if (t->wait.kind != kind || wait_target(&t->wait) != target) continue;
        ++*count;
        if (!best || t->priority < best->priority || (t->priority == best->priority && t->wait.order < best->wait.order)) best = t;
    }
    return best;
}
static void wait_end(thread *t) {
    thread **p = &g_waiting;
    while (*p != t) p = &(*p)->next_waiting;
    *p = t->next_waiting;
    t->wait.kind = WAIT_NONE;
}
static void wake(thread *t, int64_t result) {
    wait_end(t);
    t->woken = true;
    t->result = result;
    pthread_cond_signal(&t->wake);
}
static struct timespec realtime_in(int64_t ns) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    int64_t nsec = t.tv_nsec + ns % 1000000000;
    return (struct timespec){t.tv_sec + ns / 1000000000 + nsec / 1000000000, nsec % 1000000000};
}
// Until woken (its result) or ns have passed (KR_TIMED_OUT; negative: no limit)
static int64_t block(thread *t, wait_state wait, int64_t ns) {
    if (ns == 0) return KR_TIMED_OUT;
    t->wait = wait;
    t->wait.order = ++g_wait_order;
    t->woken = false;
    t->next_waiting = g_waiting;
    g_waiting = t;
    struct timespec until = realtime_in(ns > 0 ? ns : 0);
    while (!t->woken) {
        int late = ns > 0 ? pthread_cond_timedwait(&t->wake, &G, &until) : pthread_cond_wait(&t->wake, &G);
        if (late != ETIMEDOUT || t->woken) continue;
        wait_end(t);
        return KR_TIMED_OUT;
    }
    return t->result;
}

// ---------- Locks, condition variables, addresses (holding G) ----------
static uint32_t load(uint64_t a) { return __atomic_load_n((uint32_t *)a, __ATOMIC_SEQ_CST); }
static void store(uint64_t a, uint32_t v) { __atomic_store_n((uint32_t *)a, v, __ATOMIC_SEQ_CST); }
static bool swap_if(uint64_t a, uint32_t *expected, uint32_t v) {
    return __atomic_compare_exchange_n((uint32_t *)a, expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static void unlock(uint64_t word) {   // to the first thread waiting for it
    int waiters;
    thread *t = first_waiter(WAIT_LOCK, word, &waiters);
    store(word, t ? t->wait.lock.tag | (waiters > 1 ? HAS_WAITERS : 0) : 0);
    if (t) wake(t, 0);
}
static int64_t arbitrate_lock(uint32_t owner, uint64_t word, uint32_t tag) {
    if (load(word) != (owner | HAS_WAITERS)) return 0;   // it changed hands meanwhile: user mode looks again
    return block(self(), (wait_state){.kind = WAIT_LOCK, .lock = {word, tag}}, -1);
}
// The key is set before the lock is released: the SDK's Signal reads it in user mode, without G, and makes no kernel call while it is 0. A thread that
// takes the lock in between would otherwise see 0 and wake nobody, and this one would wait for good
static int64_t wait_key(uint64_t word, uint64_t key, uint32_t tag, int64_t ns) {
    store(key, 1);
    unlock(word);
    return block(self(), (wait_state){.kind = WAIT_KEY, .condition = {key, word, tag}}, ns);
}
static void relock(thread *t) {   // a signalled waiter takes its lock, or waits for it behind those already waiting
    uint64_t word = t->wait.condition.word;
    uint32_t tag = t->wait.condition.tag, v = load(word);
    while (!swap_if(word, &v, v ? v | HAS_WAITERS : tag)) {}
    if (!v) { wake(t, 0); return; }
    t->wait = (wait_state){.kind = WAIT_LOCK, .order = ++g_wait_order, .lock = {word, tag}};
}
static void signal_key(uint64_t key, int count) {   // count <= 0: every waiter
    int waiters;
    thread *t = first_waiter(WAIT_KEY, key, &waiters);
    for (int n = 0; t && (count <= 0 || n < count); n++) {
        relock(t);
        t = first_waiter(WAIT_KEY, key, &waiters);
    }
    if (!t) store(key, 0);
}

typedef enum { IF_LESS, DECREMENT_IF_LESS, IF_EQUAL, IF_EQUAL_64 } address_wait;
static int64_t wait_for_address(uint64_t address, uint32_t type, uint64_t value, int64_t ns) {
    if (address & (type == IF_EQUAL_64 ? 7 : 3)) return KR_INVALID_ADDRESS;
    if (type > IF_EQUAL_64) return KR_INVALID_ENUM;
    int32_t wanted = (int32_t)value;
    uint32_t v = load(address);
    bool waits = false;
    switch ((address_wait)type) {
    case IF_LESS: waits = (int32_t)v < wanted; break;
    case DECREMENT_IF_LESS:
        while ((int32_t)v < wanted && !(waits = swap_if(address, &v, v - 1))) {}
        break;
    case IF_EQUAL: waits = (int32_t)v == wanted; break;
    case IF_EQUAL_64: waits = __atomic_load_n((uint64_t *)address, __ATOMIC_SEQ_CST) == value; break;
    }
    return waits ? block(self(), (wait_state){.kind = WAIT_ADDRESS, .address = address}, ns) : KR_INVALID_STATE;
}

typedef enum { JUST_SIGNAL, INCREMENT_IF_EQUAL, BY_WAITERS_IF_EQUAL } address_signal;
static int64_t signal_to_address(uint64_t address, uint32_t type, int32_t value, int count) {
    if (address & 3) return KR_INVALID_ADDRESS;
    if (type > BY_WAITERS_IF_EQUAL) return KR_INVALID_ENUM;
    int waiters;
    thread *t = first_waiter(WAIT_ADDRESS, address, &waiters);
    if (type != JUST_SIGNAL) {
        int32_t change = 1;
        if (type == BY_WAITERS_IF_EQUAL && waiters) change = count <= 0 || waiters <= count ? -1 : 0;
        uint32_t expected = (uint32_t)value;
        if (!swap_if(address, &expected, (uint32_t)(value + change))) return KR_INVALID_STATE;
    }
    for (int n = 0; t && (count <= 0 || n < count); n++) {
        wake(t, 0);
        t = first_waiter(WAIT_ADDRESS, address, &waiters);
    }
    return 0;
}

// ---------- Events and waits for several objects (holding G) ----------
#define WOKEN_BY (1ll << 32)   // a wait's result: this + the index of the handle that ended it

// The signal itself ends the wait, with the handle's index: a waiter that looked again when it ran could miss an event cleared right after
static void signaled(const void *object) {
    for (thread *t = g_waiting, *next; t; t = next) {
        next = t->next_waiting;
        for (int i = 0; t->wait.kind == WAIT_OBJECTS && i < t->wait.objects.count; i++)
            if (object_of(t->wait.objects.handles[i])->event == object) wake(t, WOKEN_BY + i);
    }
}
static int64_t wait_objects(const uint32_t *handles, int count, int64_t ns, uint64_t *index) {
    *index = 0;
    for (int i = 0; i < count; i++) {
        const object *o = object_of(handles[i]);
        if (o->kind != OBJECT_THREAD && o->kind != OBJECT_EVENT_READ) return KR_INVALID_HANDLE;
        if (o->kind == OBJECT_THREAD ? o->thread->exited : o->event->signaled) { *index = (uint64_t)i; return 0; }
    }
    thread *t = self();
    if (ns && t->cancelled) { t->cancelled = false; return KR_CANCELLED; }
    int64_t r = block(t, (wait_state){.kind = WAIT_OBJECTS, .objects = {handles, count}}, ns);
    if (r < WOKEN_BY) return r;
    *index = (uint64_t)(r - WOKEN_BY);
    return 0;
}
static int64_t signal_event(uint32_t handle) {
    object *o = object_of(handle);
    if (o->kind != OBJECT_EVENT_WRITE) return KR_INVALID_HANDLE;
    o->event->signaled = true;
    signaled(o->event);
    return 0;
}
static int64_t clear_event(uint32_t handle, bool only_if_set) {   // ClearEvent, by either end | ResetSignal, by the read end
    object *o = object_of(handle);
    if (o->kind == OBJECT_THREAD && only_if_set) return KR_INVALID_STATE;
    if (o->kind != OBJECT_EVENT_READ && (only_if_set || o->kind != OBJECT_EVENT_WRITE)) return KR_INVALID_HANDLE;
    if (only_if_set && !o->event->signaled) return KR_INVALID_STATE;
    o->event->signaled = false;
    return 0;
}
static int64_t cancel_synchronization(thread *t) {   // the wait it is in, else its next one
    if (t->wait.kind == WAIT_OBJECTS) wake(t, KR_CANCELLED);
    else t->cancelled = true;
    return 0;
}

// Events of the service layer: a guest SystemEvent and the write end of its kernel event, for as long as that handle is open
typedef struct { void *event; uint32_t writable; } binding;
static binding g_bound[512];
static int g_bounds;
static int bound_index(const void *event) {
    int i = 0;
    while (i < g_bounds && g_bound[i].event != event) i++;
    return i;
}
static void unbind(uint32_t writable) {
    for (int i = 0; i < g_bounds; i++)
        if (g_bound[i].writable == writable) g_bound[i--] = g_bound[--g_bounds];
}
void hle_bind_system_event(void *event, int autoclear) {   // on a guest thread: the SDK makes the event
    pthread_mutex_lock(&G);
    bool bound = bound_index(event) < g_bounds;
    pthread_mutex_unlock(&G);
    if (bound) return;
    uint32_t (*create)(void *, int, int) = sdk_symbol("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
    uint32_t (*writable)(const void *) = sdk_symbol("_ZN2nn2os30GetWritableHandleOfSystemEventEPKNS0_15SystemEventTypeE");
    self();
    if (create(event, autoclear, 1)) die("the SDK made no SystemEvent");   // (guest code: not under G, which its calls take)
    uint32_t handle = writable(event);
    HOLD(&G);
    if (g_bounds == sizeof g_bound / sizeof *g_bound) die("too many SystemEvents of the host");
    g_bound[g_bounds++] = (binding){event, handle};
}
void hle_signal_system_event(void *event) {   // on any thread, once it is bound
    pthread_mutex_lock(&G);
    int i = bound_index(event);
    if (i < g_bounds) signal_event(g_bound[i].writable);
    pthread_mutex_unlock(&G);
    if (i < g_bounds) return;
    hle_bind_system_event(event, 0);
    hle_signal_system_event(event);
}

static void thread_free(thread *t) {
    thread **p = &g_threads;
    while (*p != t) p = &(*p)->next;
    *p = t->next;
    pthread_cond_destroy(&t->wake);
    free(t);
}
static void close_handle(uint32_t handle) {
    object *o = object_of(handle), was = *o;
    *o = (object){0};
    switch (was.kind) {
    case OBJECT_NONE: break;
    case OBJECT_THREAD:
        was.thread->closed = true;
        if (was.thread->exited) thread_free(was.thread);
        break;
    case OBJECT_EVENT_WRITE: unbind(handle); __attribute__((fallthrough));
    case OBJECT_EVENT_READ:
        if (--was.event->ends == 0) free(was.event);
        break;
    }
}
static void create_event(uint64_t *regs) {
    event *e = calloc(1, sizeof *e);
    e->ends = 2;
    regs[1] = handle_new((object){OBJECT_EVENT_WRITE, .event = e});
    regs[2] = handle_new((object){OBJECT_EVENT_READ, .event = e});
}

// ---------- Threads ----------
extern void dm_thread_enter(uint64_t entry, uint64_t arg, uint64_t sp, uint64_t *host_stack_top);   // entry.S
void crash_thread_init(void);
void guest_thread_init(void);

static thread *thread_new(int priority, int core) {
    HOLD(&G);
    thread *t = calloc(1, sizeof *t);
    *t = (thread){.next = g_threads, .id = 0x51 + g_created++, .priority = priority, .ideal_core = core, .core = core, .cores = 1ull << core};
    pthread_cond_init(&t->wake, NULL);
    t->handle = handle_new((object){OBJECT_THREAD, .thread = t});
    return g_threads = t;
}
static void thread_adopt(thread *t) {   // by the host thread that runs it
    pthread_setspecific(g_self, t);
    t->pthread = pthread_self();
    t->host = dm_hthread_self();
    t->slots = dm_slot_base();
}
// Once G is released a waiter may free t and unmap the guest stack; this runs on the thread's host stack, as every kernel call (hstack.S)
static _Noreturn void exit_thread(thread *t) {
    pthread_mutex_lock(&G);
    t->exited = true;
    signaled(t);
    pthread_setspecific(g_self, NULL);
    if (t->closed) thread_free(t);
    pthread_mutex_unlock(&G);
    pthread_exit(NULL);
}
static void *thread_main(void *p) {
    thread *t = p;
    dm_self_interactive();
    crash_thread_init();
    guest_thread_init();
    pthread_mutex_lock(&G);
    thread_adopt(t);
    while (!t->started) pthread_cond_wait(&t->wake, &G);
    pthread_mutex_unlock(&G);
    dm_thread_enter(t->entry, t->arg, t->stack_top, &t->host_stack_top);
    die("a guest thread's entry returned");
}
void dm_thread_returned(void) { die("a guest thread's entry returned (Horizon wants ExitThread)"); }

uint32_t svc_thread_main_init(void) {   // the main thread's handle
    pthread_key_create(&g_self, NULL);
    thread *t = thread_new(MAIN_PRIORITY, PROCESS_CORE);
    t->started = true;
    thread_adopt(t);
    return t->handle;
}

static int64_t create_thread(uint64_t *regs) {
    int core = (int)regs[5] == -2 ? PROCESS_CORE : (int)regs[5];   // -2: the process's
    if (core < 0 || core >= 64 || !(PROCESS_CORES >> core & 1)) return KR_INVALID_CORE;
    thread *t = thread_new((int)regs[4], core);
    t->entry = regs[1];
    t->arg = regs[2];
    t->stack_top = regs[3] & ~15ull;
    regs[1] = t->handle;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1 << 20);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t started;
    if (pthread_create(&started, &a, thread_main, t)) die("no host thread for a guest thread");
    pthread_attr_destroy(&a);
    return 0;
}

// The host pins no thread; the core a thread is on is kept because GetCurrentProcessorNumber answers from it
static int64_t set_core_mask(thread *t, int ideal, uint64_t cores) {   // ideal: -1 none, -2 the process's (and only it), -3 as it is
    if (ideal == -2) cores = 1ull << (ideal = PROCESS_CORE);
    if (cores & ~(uint64_t)PROCESS_CORES || ideal < -3 || ideal > 3) return KR_INVALID_CORE;
    if (!cores) return KR_INVALID_COMBINATION;
    if (ideal == -3) ideal = t->ideal_core;
    if (ideal >= 0 && !(cores >> ideal & 1)) return KR_INVALID_COMBINATION;
    t->ideal_core = ideal;
    t->cores = cores;
    if (!(cores >> t->core & 1)) t->core = ideal >= 0 ? ideal : 63 - __builtin_clzll(cores);
    return 0;
}

int dm_live_threads(void) {
    HOLD(&G);
    int n = 0;
    for (thread *t = g_threads; t; t = t->next) n += t->started && !t->exited;
    return n;
}

void *dm_guest_thread_spawn(void (*fn)(void *), void *arg, int priority, size_t stack_size) {
    int (*create)(void *, void *, void *, void *, size_t, int) = sdk_symbol("_ZN2nn2os12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mi");
    void (*start)(void *) = sdk_symbol("_ZN2nn2os11StartThreadEPNS0_10ThreadTypeE");
    stack_size = (stack_size + 0xfff) & ~(size_t)0xfff;
    void *type = calloc(1, 0x200), *stack = aligned_alloc(0x1000, stack_size);   // nn::os::ThreadType is 0x1c0 bytes
    if (create(type, dm_hwrap((void *)fn), arg, stack, stack_size, priority)) die("the SDK made no thread for the host");
    start(type);
    return type;
}
void dm_guest_thread_join(void *type) {
    ((void (*)(void *))sdk_symbol("_ZN2nn2os10WaitThreadEPNS0_10ThreadTypeE"))(type);
    ((void (*)(void *))sdk_symbol("_ZN2nn2os13DestroyThreadEPNS0_10ThreadTypeE"))(type);
}

// ---------- Sleep ----------
// A thread that polls with short sleeps (no other kernel call and at most 20 µs of its own code between two of them) sleeps longer once it has done so
// for 2 ms: an eighth of that time, at most 100 µs. It saves a phone a third of its wakeups
enum { NAP = 1000000, NAP_GAP = 20000, NAP_PATIENCE = 2000000, NAP_LONGEST = 100000 };
static uint64_t nap_length(thread *t, uint64_t now, uint64_t asked) {
    if (t->svc_count != t->nap.svc + 1 || now - t->nap.ended > NAP_GAP) t->nap.began = now;
    uint64_t polling = now - t->nap.began;
    if (polling < NAP_PATIENCE || asked >= NAP_LONGEST) return asked;
    uint64_t longer = polling / 8 < NAP_LONGEST ? polling / 8 : NAP_LONGEST;
    return longer > asked ? longer : asked;
}
// In steps of three quarters of what is left: one sleep ends late by a share of its length (timer slack), and the game paces itself with this
static void sleep_until(uint64_t end) {
    uint64_t now = now_ns();
    do {
        uint64_t left = end - now, step = left < 100000 ? left : left - left / 4;
        nanosleep(&(struct timespec){(time_t)(step / 1000000000), (long)(step % 1000000000)}, NULL);
        now = now_ns();
    } while (now + 20000 < end);
}
static void sleep_thread(thread *t, int64_t ns) {
    if (ns <= 0) { sched_yield(); return; }   // 0, -1, -2: kinds of yield
    uint64_t now = now_ns();
    if (ns >= NAP) { sleep_until(now + (uint64_t)ns); return; }
    sleep_until(now + nap_length(t, now, (uint64_t)ns));
    t->nap.svc = t->svc_count;
    t->nap.ended = now_ns();
}

// ---------- Pausing a thread and reading its registers: the IL2CPP garbage collector stops the world with it ----------
// A thread in a kernel call counts as stopped at once and stops on its way out of it (thr_svc_exit). One in guest code, or parked in a wait of the
// host's libc inside a host call, is suspended where it is: it holds no lock another host call needs. Any other host code is let go on until then.
static uint64_t g_wait_stub[16];
static void find_wait_stubs(void) {
#ifdef __APPLE__
    static const char *const names[] = {"__psynch_cvwait", "__semwait_signal", "__semwait_signal_nocancel", "semaphore_wait_trap", "semaphore_timedwait_trap",
                                        "mach_msg_trap", "mach_msg2_trap", "__select", "kevent", "kevent_id", "__workq_kernreturn"};
#else   // bionic's futex waits go through syscall()
    static const char *const names[] = {"syscall", "nanosleep", "clock_nanosleep", "epoll_pwait", "ppoll"};
#endif
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) g_wait_stub[i] = (uint64_t)dlsym(RTLD_DEFAULT, names[i]);
}
static bool in_wait_stub(uint64_t pc) {
    for (unsigned i = 0; i < sizeof g_wait_stub / sizeof *g_wait_stub; i++)
        if (g_wait_stub[i] && pc - g_wait_stub[i] < 0x40) return true;
    return false;
}
// In a rewriter's block the guest's values of the registers it borrows are below sp, where the collector does not look
static bool in_rewritten_block(uint64_t pc) { module_t *m = module_of((void *)pc); return m && pc >= (uint64_t)m->base + m->patch_off; }

void thr_svc_enter(uint64_t *regs, uint64_t pc) {
    thread *t = self_or_null();
    if (!t) return;
    t->svc_regs = regs;
    t->svc_pc = pc;
    t->svc_count++;
    atomic_store(&t->in_svc, true);
}
void thr_svc_exit(void) {
    thread *t = self_or_null();
    if (!t) return;
    atomic_store(&t->in_svc, false);   // before the look at pause, as the pauser sets pause before it looks at in_svc: one of the two sees the other
    if (!atomic_load(&t->pause)) return;
    pthread_mutex_lock(&G);
    atomic_store(&t->parked, true);
    while (atomic_load(&t->pause)) pthread_cond_wait(&t->wake, &G);
    atomic_store(&t->parked, false);
    pthread_mutex_unlock(&G);
}

static bool in_kernel_call(thread *t) { return atomic_load(&t->in_svc) || atomic_load(&t->parked); }
static stop_kind stop(thread *t) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, find_wait_stubs);
    for (int tries = 0;; tries++) {
        if (in_kernel_call(t)) return STOP_IN_SVC;
        if (!t->host || dm_hthread_suspend(t->host)) { usleep(20); continue; }   // started a moment ago
        dm_regs r;
        uint64_t pc = dm_hthread_regs(t->host, &r, 0) ? 0 : r.pc;
        bool block = in_rewritten_block(pc) && tries < 2000;   // (one can spin on a lock the pauser holds: not for ever)
        if (!in_kernel_call(t) && !block && (module_of((void *)pc) || in_wait_stub(pc))) return STOP_SUSPENDED;
        dm_hthread_resume(t->host);
        if (tries == 100000) LOG("[red] thread %#x stays in host code (pc=%#llx): the garbage collector waits for it", t->handle, pc);
        usleep(20);
    }
}
static int64_t set_activity(uint32_t handle, uint32_t activity) {   // 0 runs, 1 paused
    if (activity > 1) return KR_INVALID_ENUM;
    bool pause = activity == 1;
    pthread_mutex_lock(&G);
    thread *t = thread_of(handle);
    int64_t bad = !t ? KR_INVALID_HANDLE : t == self() ? KR_BUSY : !t->started || t->exited || atomic_load(&t->pause) == pause ? KR_INVALID_STATE : 0;
    if (!bad) atomic_store(&t->pause, pause);
    if (!bad && !pause) {
        if (t->stopped == STOP_SUSPENDED) dm_hthread_resume(t->host);
        t->stopped = STOP_NONE;
        pthread_cond_broadcast(&t->wake);
    }
    pthread_mutex_unlock(&G);
    if (!bad && pause) t->stopped = stop(t);
    return bad;
}

typedef struct { uint64_t x[29], fp, lr, sp, pc; uint32_t psr, _pad; uint8_t v[32][16]; uint32_t fpcr, fpsr; uint64_t tls; } thread_context;
_Static_assert(sizeof(thread_context) == 0x320 && offsetof(thread_context, v) == 0x110, "ThreadContext");
static uint64_t slot_of(const thread *t, dm_slot k) { return ((const uint64_t *)t->slots)[k]; }

static void context_in_host_call(const thread *t, const uint64_t *record, thread_context *c) {   // the guest's state at the call (hstack.S)
    memcpy(c->x, record + 4, 9 * 8);
    memcpy(c->x + 19, record + 14, 10 * 8);
    c->x[18] = slot_of(t, g_key18);
    c->fp = record[0];
    c->lr = c->pc = record[1];
    c->sp = record[2];
}
static void context_in_svc(const thread *t, thread_context *c) {   // what the call preserves; the rest reads 0, as on the console
    const uint64_t *regs = t->svc_regs;                            // entry.S: x0-x30, at +256 the vectors, at +800 the record
    memcpy(c->x + 19, regs + 19, 10 * 8);
    memcpy(c->v + 8, (const uint8_t *)regs + 256 + 8 * 16, 8 * 16);
    c->fp = regs[29];
    c->sp = regs[(800 + 16) / 8];
    c->lr = *(const uint64_t *)(c->sp - 8);                        // the gate block keeps it just below the guest's sp
    c->pc = t->svc_pc;
}
static void context_suspended(const thread *t, thread_context *c) {
    dm_regs r = {0};
    if (dm_hthread_regs(t->host, &r, 1)) die("a stopped thread's registers cannot be read");
    memcpy(c->x, r.x, sizeof r.x);
    memcpy(c->v, r.v, sizeof r.v);
    c->x[18] = slot_of(t, g_key18);
    c->fp = r.fp;
    c->lr = r.lr;
    c->sp = r.sp;
    c->pc = r.pc;
    c->psr = r.cpsr;
    c->fpcr = r.fpcr;
    c->fpsr = r.fpsr;
}
static int64_t get_context(thread_context *c, uint32_t handle) {
    enum { HOST_CALL = 1, RECORD_KIND = 13 };
    pthread_mutex_lock(&G);
    thread *t = thread_of(handle);
    int64_t bad = !t ? KR_INVALID_HANDLE : t == self() ? KR_BUSY : !atomic_load(&t->pause) ? KR_INVALID_STATE : 0;
    pthread_mutex_unlock(&G);
    if (bad) return bad;
    memset(c, 0, sizeof *c);
    if (t->exited) return 0;
    const uint64_t *record = dm_hstack_record(t->slots, t->host_stack_top);
    if (record && record[RECORD_KIND] == HOST_CALL) context_in_host_call(t, record, c);
    else if (t->stopped == STOP_IN_SVC) context_in_svc(t, c);
    else context_suspended(t, c);
    c->tls = slot_of(t, g_keytls);
    return 0;
}

// ---------- The calls ----------
static int64_t thread_call(int number, thread *t, uint64_t *regs) {   // about one thread (holding G)
    if (!t) return KR_INVALID_HANDLE;
    switch (number) {
    case SVC_START_THREAD: t->started = true; pthread_cond_signal(&t->wake); return 0;
    case SVC_GET_THREAD_PRIORITY: regs[1] = (uint64_t)t->priority; return 0;
    case SVC_SET_THREAD_PRIORITY: t->priority = (int)regs[1]; return 0;
    case SVC_GET_THREAD_CORE_MASK: regs[1] = (uint32_t)t->ideal_core; regs[2] = t->cores; return 0;
    case SVC_SET_THREAD_CORE_MASK: return set_core_mask(t, (int)regs[1], regs[2]);
    case SVC_GET_THREAD_ID: regs[1] = t->id; return 0;
    default: return cancel_synchronization(t);
    }
}
static int64_t locked_call(int number, uint64_t *regs) {   // holding G; -1: none of these
    uint32_t w0 = (uint32_t)regs[0], w1 = (uint32_t)regs[1], w2 = (uint32_t)regs[2];
    switch (number) {
    case SVC_START_THREAD: case SVC_SET_THREAD_PRIORITY: case SVC_SET_THREAD_CORE_MASK: case SVC_CANCEL_SYNCHRONIZATION:
        return thread_call(number, thread_of(w0), regs);
    case SVC_GET_THREAD_PRIORITY: case SVC_GET_THREAD_ID: return thread_call(number, thread_of(w1), regs);
    case SVC_GET_THREAD_CORE_MASK: return thread_call(number, thread_of(w2), regs);
    case SVC_SIGNAL_EVENT: return signal_event(w0);
    case SVC_CLEAR_EVENT: case SVC_RESET_SIGNAL: return clear_event(w0, number == SVC_RESET_SIGNAL);
    case SVC_CREATE_EVENT: create_event(regs); return 0;
    case SVC_CLOSE_HANDLE: close_handle(w0); return 0;
    case SVC_WAIT_SYNCHRONIZATION: return wait_objects((const uint32_t *)regs[1], (int)w2, (int64_t)regs[3], &regs[1]);
    case SVC_ARBITRATE_LOCK: return arbitrate_lock(w0, regs[1], w2);
    case SVC_ARBITRATE_UNLOCK: unlock(regs[0]); return 0;
    case SVC_WAIT_KEY: return wait_key(regs[0], regs[1], w2, (int64_t)regs[3]);
    case SVC_SIGNAL_KEY: signal_key(regs[0], (int)w1); return 0;
    case SVC_WAIT_FOR_ADDRESS: return wait_for_address(regs[0], w1, regs[2], (int64_t)regs[3]);
    case SVC_SIGNAL_TO_ADDRESS: return signal_to_address(regs[0], w1, (int32_t)w2, (int)regs[3]);
    default: return -1;
    }
}
bool svc_thread(int number, uint64_t *regs) {   // false: not a call of threads or synchronization
    uint64_t handle = regs[0];
    int64_t r;
    switch (number) {
    case SVC_CREATE_THREAD: r = create_thread(regs); break;
    case SVC_EXIT_THREAD: exit_thread(self());
    case SVC_SLEEP_THREAD: sleep_thread(self(), (int64_t)regs[0]); return true;
    case SVC_GET_CURRENT_PROCESSOR: r = self()->core; break;
    case SVC_SET_THREAD_ACTIVITY: r = set_activity((uint32_t)regs[0], (uint32_t)regs[1]); break;
    case SVC_GET_THREAD_CONTEXT: r = get_context((thread_context *)regs[0], (uint32_t)regs[1]); break;
    default:
        pthread_mutex_lock(&G);
        r = locked_call(number, regs);
        pthread_mutex_unlock(&G);
        if (r < 0) return false;
    }
    if (r == KR_INVALID_HANDLE) LOG("[red] svc %#x: invalid handle (x0=%#llx)", number, handle);
    regs[0] = (uint64_t)r;
    return true;
}

// ---------- The threads, for the crash report ----------
static const char *thread_name(const thread *t, char *out, size_t n) {   // nn::os::ThreadType keeps a pointer to it at +0x1a0
    uint64_t at = 0;
    if (!t->arg) return "main thread";
    if (!dm_mem_read(&at, t->arg + 0x1a0, 8) || !dm_mem_read(out, at, n - 1)) return "?";
    out[n - 1] = 0;
    return out;
}
const char *thr_cur_name(char *out, size_t n) { thread *t = self_or_null(); return t ? thread_name(t, out, n) : NULL; }
int thr_name_of(pthread_t pthread, char *out, size_t n) {
    HOLD(&G);
    char name[64];
    thread *t = g_threads;
    while (t && (t->exited || !pthread_equal(t->pthread, pthread))) t = t->next;
    if (t) snprintf(out, n, "%#x %s", t->handle, thread_name(t, name, sizeof name));
    return t != NULL;
}

static void print_backtrace(dm_hthread_t host) {
    enum { FRAMES = 24 };
    uint64_t frame[2], pcs[FRAMES];
    int n = 0, jumps = 0;
    dm_regs r = {0};
    if (!host || host == dm_hthread_self() || dm_hthread_suspend(host)) return;   // while it is stopped nothing that takes a lock: it may hold it
    if (!dm_hthread_regs(host, &r, 0)) pcs[n++] = r.pc;
    for (uint64_t fp = r.fp; n && n < FRAMES && fp && dm_mem_read(frame, fp, sizeof frame); fp = frame[0]) {
        pcs[n++] = frame[1];
        if (!dm_fp_step_ok(fp, frame[0], &jumps)) break;
    }
    dm_hthread_resume(host);
    fprintf(stderr, "[dm]    ");
    for (int i = 0; i < n; i++) {
        module_t *m = module_of((void *)pcs[i]);
        Dl_info f = {0};
        if (!m) dladdr((void *)pcs[i], &f);
        fprintf(stderr, " %s+%#llx", m ? m->name : f.dli_sname ? f.dli_sname : "?", pcs[i] - (m ? (uint64_t)m->base : (uint64_t)f.dli_saddr));
    }
    fputc('\n', stderr);
}
void svc_thread_dump(void) {   // (takes no lock: one of the threads may have crashed holding it)
    static const char *const waits[] = {"runs", "waits for lock", "waits for condition", "waits for address", "waits for objects"};
    static dm_hthread_t hosts[512];
    char name[32];
    for (thread *t = g_threads; t; t = t->next) {
        if (t->exited) continue;
        fprintf(stderr, "[dm] thread %#x \"%s\" priority %d %s %#llx%s\n", t->handle, thread_name(t, name, sizeof name), t->priority, waits[t->wait.kind],
                wait_target(&t->wait), t == self_or_null() ? " (writes this)" : "");
        for (int i = 0; t->wait.kind == WAIT_OBJECTS && i < t->wait.objects.count; i++)
            fprintf(stderr, "[dm]     object %#x\n", t->wait.objects.handles[i]);
        print_backtrace(t->host);
    }
    int n = dm_hthreads_all(hosts, 512);
    for (int i = 0; i < n; i++) {
        thread *t = g_threads;
        while (t && t->host != hosts[i]) t = t->next;
        if (t) continue;
        fprintf(stderr, "[dm] host thread %#lx\n", (unsigned long)hosts[i]);
        print_backtrace(hosts[i]);
    }
    dm_hthreads_release(hosts, n);
}
