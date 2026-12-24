// link: host/runtime/thread.c host/runtime/entry.S host/runtime/hstack.S host/runtime/hstack.c host/runtime/plat_apple.c
// Guest threads and their kernel calls (hle/hle_thread.c) through the real gate: each test thread runs on a guest stack of its own and calls as the
// SDK does, its user-mode halves of a lock and a condition variable included.
#include "../hle/hle_thread.c"
#include "../game.h"
#include <sys/mman.h>

uint64_t g_t0_ns;
struct dm_flags g_flag;
dm_slot g_key18, g_keytls, g_keytlr, g_keygate;
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
void crash_thread_init(void) {}
uint64_t unimpl_c(unsigned stub, uint64_t *regs) { (void)regs; die("stub %u", stub); }
uint64_t gate_dispatch(uint64_t ret, uint64_t *regs) {   // (the test's guest code has the number in x16)
    thr_svc_enter(regs, ret);
    if (!svc_thread((int)regs[16], regs)) die("svc %#llx", regs[16]);
    thr_svc_exit();
    return regs[0];
}
static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

// ---------- Guest code ----------
__attribute__((naked)) static uint64_t gate(uint64_t regs[4], uint64_t number) {
    __asm__("stp x29, x30, [sp, #-32]!\n mov x29, sp\n str x0, [sp, #16]\n mov x16, x1\n mov x9, x0\n ldp x0, x1, [x9]\n ldp x2, x3, [x9, #16]\n ldp x4, x5, [x9, #32]\n"
            "stp x29, x30, [sp, #-16]!\n bl _dm_gate\n ldp x29, x30, [sp], #16\n"
            "ldr x9, [sp, #16]\n stp x0, x1, [x9]\n str x2, [x9, #16]\n ldp x29, x30, [sp], #32\n ret");
}
typedef struct { uint64_t x[6]; } registers;
#define SVC(number, ...) ({ registers r_ = {{__VA_ARGS__}}; gate(r_.x, number); r_; })

enum { STACK = 64 << 10 };
typedef struct { void (*run)(void *); void *arg; uint8_t *stack; uint32_t handle; } guest;
static void guest_entry(guest *g) { g->run(g->arg); SVC(SVC_EXIT_THREAD); }
static void begin(guest *g, void (*run)(void *), void *arg, int priority) {
    if (!g->stack) g->stack = mmap(NULL, STACK, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    g->run = run;
    g->arg = arg;
    registers r = SVC(SVC_CREATE_THREAD, 0, (uint64_t)guest_entry, (uint64_t)g, (uint64_t)g->stack + STACK, (uint64_t)priority, 0);
    CHECK(r.x[0] == 0);
    g->handle = (uint32_t)r.x[1];
    CHECK(SVC(SVC_START_THREAD, g->handle).x[0] == 0);
}
static uint64_t wait_for(uint32_t handle, int64_t ns) { return SVC(SVC_WAIT_SYNCHRONIZATION, 0, (uint64_t)&handle, 1, (uint64_t)ns).x[0]; }
static void finish(guest *g) {
    CHECK(wait_for(g->handle, -1) == 0);
    SVC(SVC_CLOSE_HANDLE, g->handle);
}

// ---------- The SDK's lock and condition variable ----------
typedef struct { _Atomic uint32_t word, key; } monitor;
static uint32_t me(void) { return self()->handle; }
static void enter(monitor *m) {
    uint32_t v = 0;
    while (!atomic_compare_exchange_strong(&m->word, &v, me())) {
        uint32_t owner = v & ~HAS_WAITERS;
        if (!v || (!(v & HAS_WAITERS) && !atomic_compare_exchange_strong(&m->word, &v, v | HAS_WAITERS))) { v = 0; continue; }
        SVC(SVC_ARBITRATE_LOCK, owner, (uint64_t)&m->word, me());
        if ((atomic_load(&m->word) & ~HAS_WAITERS) == me()) return;
        v = 0;
    }
}
static void leave(monitor *m) {
    uint32_t v = me();
    if (!atomic_compare_exchange_strong(&m->word, &v, 0)) SVC(SVC_ARBITRATE_UNLOCK, (uint64_t)&m->word);
}
static uint64_t wait_signal(monitor *m, int64_t ns) {
    uint64_t r = SVC(SVC_WAIT_KEY, (uint64_t)&m->word, (uint64_t)&m->key, me(), (uint64_t)ns).x[0];
    if (r) enter(m);
    return r;
}
static void notify(monitor *m, int count) { if (atomic_load(&m->key)) SVC(SVC_SIGNAL_KEY, (uint64_t)&m->key, (uint64_t)count); }

static monitor g_m;
static int g_turn, g_order[3], g_ordered;
static void take_turns(void *arg) {   // a lost wakeup would leave both waiting for good
    for (int i = 0; i < 20000; i++) {
        enter(&g_m);
        while (g_turn != (int)(intptr_t)arg) wait_signal(&g_m, -1);
        g_turn ^= 1;
        leave(&g_m);
        notify(&g_m, 1);
    }
}
static void wait_in_line(void *arg) {
    enter(&g_m);
    wait_signal(&g_m, -1);
    g_order[g_ordered++] = (int)(intptr_t)arg;
    leave(&g_m);
}
static int waiting(void) {
    int n = 0;
    pthread_mutex_lock(&G);
    for (thread *t = g_waiting; t; t = t->next_waiting) n++;
    pthread_mutex_unlock(&G);
    return n;
}
static void until_waiting(int n) { while (waiting() != n) usleep(100); }
static _Atomic int g_round, g_seen;
static int g_early;
static void *watch_release(void *rounds) {   // a thread that finds the lock free finds the key set: else it would not signal
    for (int i = 1; i <= (int)(intptr_t)rounds; i++) {
        while (atomic_load(&g_round) != i) {}
        while (atomic_load(&g_m.word)) {}
        g_early += !atomic_load(&g_m.key);
        atomic_store(&g_seen, i);
    }
    return NULL;
}
static void key_before_lock(void) {
    enum { ROUNDS = 20000 };
    pthread_t t;
    pthread_create(&t, NULL, watch_release, (void *)ROUNDS);
    for (int i = 1; i <= ROUNDS; i++) {
        atomic_store(&g_m.key, 0);
        atomic_store(&g_m.word, me());
        atomic_store(&g_round, i);
        SVC(SVC_WAIT_KEY, (uint64_t)&g_m.word, (uint64_t)&g_m.key, me(), 0);
        while (atomic_load(&g_seen) != i) {}
    }
    pthread_join(t, NULL);
    CHECK(!g_early);
}
static void locks(void) {
    guest a = {0}, b = {0}, line[3] = {{0}};
    begin(&a, take_turns, (void *)0, 44);
    begin(&b, take_turns, (void *)1, 44);
    finish(&a);
    finish(&b);
    static const int priority[3] = {50, 30, 40};
    for (int i = 0; i < 3; i++) begin(&line[i], wait_in_line, (void *)(intptr_t)priority[i], priority[i]);
    until_waiting(3);
    enter(&g_m);
    notify(&g_m, -1);
    leave(&g_m);
    for (int i = 0; i < 3; i++) finish(&line[i]);
    CHECK(g_order[0] == 30 && g_order[1] == 40 && g_order[2] == 50);
    enter(&g_m);
    CHECK(wait_signal(&g_m, 1000000) == KR_TIMED_OUT);
    leave(&g_m);
    CHECK(g_m.word == 0);
}

// ---------- Addresses ----------
static _Alignas(8) int32_t g_value[2];
static uint64_t on_address(int kind, uint64_t type, int64_t value, int64_t last) {
    return SVC(kind, (uint64_t)g_value, type, (uint64_t)value, (uint64_t)last).x[0];
}
static void wait_equal(void *result) { *(uint64_t *)result = on_address(SVC_WAIT_FOR_ADDRESS, IF_EQUAL, 5, -1); }
static void addresses(void) {
    g_value[0] = 5;
    CHECK(on_address(SVC_WAIT_FOR_ADDRESS, IF_EQUAL, 4, -1) == KR_INVALID_STATE && on_address(SVC_WAIT_FOR_ADDRESS, IF_LESS, 5, -1) == KR_INVALID_STATE);
    CHECK(on_address(SVC_WAIT_FOR_ADDRESS, IF_EQUAL, 5, 0) == KR_TIMED_OUT && on_address(SVC_WAIT_FOR_ADDRESS, IF_EQUAL_64, 5, 0) == KR_TIMED_OUT);
    CHECK(on_address(SVC_WAIT_FOR_ADDRESS, DECREMENT_IF_LESS, 6, 0) == KR_TIMED_OUT && g_value[0] == 4);
    CHECK(on_address(SVC_WAIT_FOR_ADDRESS, 4, 0, 0) == KR_INVALID_ENUM && SVC(SVC_WAIT_FOR_ADDRESS, (uint64_t)g_value + 1).x[0] == KR_INVALID_ADDRESS);
    g_value[0] = 5;
    guest g[2] = {{0}};
    uint64_t result[2] = {1, 1};
    for (int i = 0; i < 2; i++) begin(&g[i], wait_equal, &result[i], 44);
    until_waiting(2);
    CHECK(on_address(SVC_SIGNAL_TO_ADDRESS, INCREMENT_IF_EQUAL, 4, 1) == KR_INVALID_STATE && waiting() == 2);
    CHECK(on_address(SVC_SIGNAL_TO_ADDRESS, BY_WAITERS_IF_EQUAL, 5, 1) == 0 && g_value[0] == 5 && waiting() == 1);
    CHECK(on_address(SVC_SIGNAL_TO_ADDRESS, BY_WAITERS_IF_EQUAL, 5, 1) == 0 && g_value[0] == 4);
    for (int i = 0; i < 2; i++) finish(&g[i]);
    CHECK(!result[0] && !result[1] && on_address(SVC_SIGNAL_TO_ADDRESS, BY_WAITERS_IF_EQUAL, 4, 1) == 0 && g_value[0] == 5);
}

// ---------- Events ----------
typedef struct { uint32_t handles[2]; registers result; } two_events;
static void wait_two(void *p) { two_events *e = p; e->result = SVC(SVC_WAIT_SYNCHRONIZATION, 0, (uint64_t)e->handles, 2, (uint64_t)-1); }
static uint32_t g_writable;
static uint32_t sdk_create(void *event) {
    registers r = SVC(SVC_CREATE_EVENT);
    g_writable = (uint32_t)r.x[1];
    *(uint32_t *)event = (uint32_t)r.x[2];
    return 0;
}
static uint32_t sdk_writable(const void *event) { (void)event; return g_writable; }
void *guest_sym(const char *name) { return strstr(name, "CreateSystemEvent") ? (void *)sdk_create : strstr(name, "GetWritable") ? (void *)sdk_writable : NULL; }
void *sdk_symbol(const char *name) { return guest_sym(name); }
static void events(void) {
    registers a = SVC(SVC_CREATE_EVENT), b = SVC(SVC_CREATE_EVENT);
    uint32_t write_b = (uint32_t)b.x[1], read_a = (uint32_t)a.x[2], read_b = (uint32_t)b.x[2];
    CHECK(wait_for(read_a, 0) == KR_TIMED_OUT && wait_for(read_a, 1000000) == KR_TIMED_OUT && wait_for(write_b, 0) == KR_INVALID_HANDLE);
    two_events two = {.handles = {read_a, read_b}};
    guest g = {0};
    begin(&g, wait_two, &two, 44);
    until_waiting(1);
    SVC(SVC_SIGNAL_EVENT, write_b);
    SVC(SVC_CLEAR_EVENT, write_b);   // before the waiter has run: the signal has ended its wait all the same
    finish(&g);
    CHECK(two.result.x[0] == 0 && two.result.x[1] == 1);
    CHECK(SVC(SVC_RESET_SIGNAL, read_b).x[0] == KR_INVALID_STATE && SVC(SVC_SIGNAL_EVENT, read_b).x[0] == KR_INVALID_HANDLE);
    begin(&g, wait_two, &two, 44);
    until_waiting(1);
    CHECK(SVC(SVC_CANCEL_SYNCHRONIZATION, g.handle).x[0] == 0);
    finish(&g);
    CHECK(two.result.x[0] == KR_CANCELLED);
    guest_event event;
    hle_signal_system_event(&event);
    CHECK(wait_for(*(uint32_t *)&event, 0) == 0);
    SVC(SVC_CLOSE_HANDLE, g_writable);   // destroyed and made again at the same place: another kernel event
    hle_bind_system_event(&event, 0);
    CHECK(wait_for(*(uint32_t *)&event, 0) == KR_TIMED_OUT);
}

// ---------- Exit: the guest stack is unmapped as soon as a waiter returns; the host's end of the thread goes on ----------
static pthread_key_t g_late;
static _Atomic int g_unmapped, g_destroyed;
static void late_destructor(void *arg) {
    volatile char work[8192];
    while (!atomic_load(&g_unmapped)) usleep(100);
    for (size_t i = 0; i < sizeof work; i += 512) work[i] = 1;
    atomic_fetch_add(&g_destroyed, (int)(intptr_t)arg);
}
static void set_late(void *arg) { pthread_setspecific(g_late, arg); }
static void exits(void) {
    pthread_key_create(&g_late, late_destructor);
    for (int i = 0; i < 32; i++) {
        guest g = {0};
        atomic_store(&g_unmapped, 0);
        begin(&g, set_late, (void *)1, 44);
        finish(&g);
        munmap(g.stack, STACK);
        atomic_store(&g_unmapped, 1);
        while (atomic_load(&g_destroyed) != i + 1) usleep(100);
    }
    CHECK(dm_live_threads() == 1);
}

// ---------- Pausing: the collector finds every register of the guest's ----------
__attribute__((naked)) static void with_registers(void *fn, uint64_t arg, uint64_t number) {   // calls fn(arg), x16 = number, x19-x28 = 19-28
    __asm__("sub sp, sp, #112\n stp x29, x30, [sp]\n stp x19, x20, [sp, #16]\n stp x21, x22, [sp, #32]\n stp x23, x24, [sp, #48]\n stp x25, x26, [sp, #64]\n stp x27, x28, [sp, #80]\n"
            "mov x29, sp\n mov x9, x0\n mov x0, x1\n mov x16, x2\n mov x1, #0\n mov x2, #0\n mov x3, #-1\n mov x19, #19\n mov x20, #20\n mov x21, #21\n mov x22, #22\n mov x23, #23\n"
            "mov x24, #24\n mov x25, #25\n mov x26, #26\n mov x27, #27\n mov x28, #28\n stp x29, x30, [sp, #-16]!\n blr x9\n ldp x29, x30, [sp], #16\n"
            "ldp x19, x20, [sp, #16]\n ldp x21, x22, [sp, #32]\n ldp x23, x24, [sp, #48]\n ldp x25, x26, [sp, #64]\n ldp x27, x28, [sp, #80]\n ldp x29, x30, [sp]\n add sp, sp, #112\n ret");
}
__attribute__((naked)) static void spin(void) { __asm__("1: ldr w9, [x0]\n cbz w9, 1b\n ret"); }   // until *x0 is set
static module_t g_module = {.name = "guest", .size = 12, .patch_off = 12};
module_t *module_of(const void *p) { return (const uint8_t *)p >= g_module.base && (const uint8_t *)p < g_module.base + g_module.size ? &g_module : NULL; }
extern void dm_gate(void);
static uint32_t g_read_end;
static _Atomic uint32_t g_go;
static pthread_mutex_t g_host_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_host_wake = PTHREAD_COND_INITIALIZER;
static double g_sum;
static void host_wait(void *unused) {
    (void)unused;
    pthread_mutex_lock(&g_host_lock);
    while (!atomic_load(&g_go)) pthread_cond_wait(&g_host_wake, &g_host_lock);
    pthread_mutex_unlock(&g_host_lock);
}
static double host_sum(int a, int b, int c, int d, int e, int f, int g, int h, double i, double j, double k, double l, double m, double n, double o, double p) {
    char here;
    CHECK(!((uint64_t)&here > self()->stack_top - STACK && (uint64_t)&here < self()->stack_top));   // on the host's stack
    return a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + p;
}
static void in_host_call(void *unused) {
    (void)unused;
    double (*sum)(int, int, int, int, int, int, int, int, double, double, double, double, double, double, double, double) = dm_hwrap(host_sum);
    g_sum = sum(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
    with_registers(dm_hwrap(host_wait), 0, 0);
}
static void in_guest_code(void *unused) { (void)unused; SVC(SVC_SLEEP_THREAD, 0); with_registers((void *)spin, (uint64_t)&g_go, 0); }
static void in_svc(void *unused) { (void)unused; with_registers((void *)dm_gate, 0, SVC_WAIT_SYNCHRONIZATION); }   // (for no object: until cancelled)
static void pause_in(void (*run)(void *)) {
    guest g = {0};
    thread_context c;
    atomic_store(&g_go, 0);
    begin(&g, run, NULL, 44);
    usleep(20000);
    CHECK(SVC(SVC_SET_THREAD_ACTIVITY, g.handle, 1).x[0] == 0 && SVC(SVC_SET_THREAD_ACTIVITY, g.handle, 1).x[0] == KR_INVALID_STATE);
    CHECK(SVC(SVC_GET_THREAD_CONTEXT, (uint64_t)&c, g.handle).x[0] == 0);
    CHECK(c.sp > (uint64_t)g.stack && c.sp < (uint64_t)g.stack + STACK);
    for (uint64_t i = 19; i < 29; i++) CHECK(c.x[i] == i);
    atomic_store(&g_go, 1);
    pthread_cond_broadcast(&g_host_wake);
    SVC(SVC_CANCEL_SYNCHRONIZATION, g.handle);
    CHECK(wait_for(g.handle, 5000000) == KR_TIMED_OUT);   // it stands still
    CHECK(SVC(SVC_SET_THREAD_ACTIVITY, g.handle, 0).x[0] == 0);
    CHECK(SVC(SVC_GET_THREAD_CONTEXT, (uint64_t)&c, g.handle).x[0] == KR_INVALID_STATE);
    finish(&g);
}

static void cores_and_naps(void) {
    thread t = {.cores = 1};
    CHECK(set_core_mask(&t, 1, 1) == KR_INVALID_COMBINATION && set_core_mask(&t, 3, 8) == KR_INVALID_CORE && set_core_mask(&t, 0, 0) == KR_INVALID_COMBINATION);
    CHECK(set_core_mask(&t, 2, 6) == 0 && t.ideal_core == 2 && t.core == 2 && set_core_mask(&t, -1, 3) == 0 && t.core == 1 && t.ideal_core == -1);
    CHECK(set_core_mask(&t, -2, 7) == 0 && t.cores == 1 && t.core == 0);
    t.nap.svc = 9;
    t.svc_count = 10;
    t.nap.ended = 5000000;
    CHECK(nap_length(&t, 5010000, 1000) == 100000 && nap_length(&t, 5010000, 500000) == 500000);   // five ms of short sleeps
    t.nap.began = 2500000;
    CHECK(nap_length(&t, 5000000, 1000) == 100000 && nap_length(&t, 4500000, 1000) == 1000);
    CHECK(nap_length(&t, 5030000, 1000) == 1000 && t.nap.began == 5030000);                        // code of its own in between: a new run
    uint64_t before = now_ns();
    SVC(SVC_SLEEP_THREAD, 3000000);
    CHECK(now_ns() - before >= 2980000);
}

int main(void) {
    alarm(60);
    if (dm_slot_create(&g_key18) || dm_slot_create(&g_keytls) || dm_slot_create(&g_keytlr) || dm_slot_create(&g_keygate)) return 1;
    g_module.base = (uint8_t *)spin;
    dm_hstack_init();
    guest_thread_init();
    svc_thread_main_init();
    key_before_lock();
    locks();
    addresses();
    events();
    exits();
    pause_in(in_svc);
    pause_in(in_host_call);
    pause_in(in_guest_code);
    CHECK(g_sum == 136);
    cores_and_naps();
    printf("t_threads: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
