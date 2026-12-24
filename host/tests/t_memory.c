// link: host/game/game.c host/gen/manosaba/game_profile.c host/runtime/plat_apple.c
// Guest memory (hle/hle_svc.c): 4 KB guest pages on the host's 16 KB ones, thread stacks, the heap, queries, and the results Horizon gives.
#include "../hle/hle_svc.c"
#include "../rodata_seal.h"
#include <setjmp.h>
#include <signal.h>

struct dm_flags g_flag;
module_t g_mod[MAX_MOD];
int g_nmod;
uint64_t guest_ns(void) { return 625; }
uint64_t now_ns(void) { return 0; }
bool svc_thread(int number, uint64_t *regs) { (void)regs; return number == 0x0B; }
int dm_live_threads(void) { return 100; }
module_t *module_of(const void *p) { (void)p; return NULL; }
void *guest_sym(const char *name) { (void)name; return NULL; }
void *sdk_symbol(const char *name) { return guest_sym(name); }
void dm_backtrace(uint64_t fp) { (void)fp; }

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
static sigjmp_buf g_back;
static bool g_probing;
static void on_fault(int s) { if (g_probing) siglongjmp(g_back, 1); signal(s, SIG_DFL); }
static bool readable(uint64_t a) {
    volatile bool ok = false;
    g_probing = true;
    if (!sigsetjmp(g_back, 1)) { (void)*(volatile uint8_t *)a; ok = true; }
    g_probing = false;
    return ok;
}
static uint8_t *at(uint64_t a) { return (uint8_t *)a; }
static uint64_t g_value;   // x1 of the last call
static uint64_t svc(int number, uint64_t a, uint64_t b, uint64_t c) {
    uint64_t r[32] = {a, b, c};
    svc_dispatch(number, r, 0);
    g_value = r[1];
    return r[0];
}
static uint64_t info(uint64_t type, uint64_t handle, uint64_t which) {
    uint64_t r[32] = {0, type, handle, which};
    svc_dispatch(SVC_GET_INFO, r, 0);
    g_value = r[1];
    return r[0];
}
static uint64_t g_told, g_told_size;
static uint8_t g_told_byte;
static void told(void *a, size_t n) { g_told = (uint64_t)a; g_told_size = n; g_told_byte = readable((uint64_t)a) ? *(uint8_t *)a : 0; }

static void physical(void) {
    enum { PAGE = 0x1000, PAGES = 2048 };
    uint64_t a = g_alias.base, host = dm_page_size();
    CHECK(svc(SVC_MAP_PHYSICAL, a + 1, PAGE, 0) == KR_INVALID_ADDRESS && svc(SVC_MAP_PHYSICAL, a, 0, 0) == KR_INVALID_SIZE);
    CHECK(svc(SVC_MAP_PHYSICAL, a + g_alias.size, PAGE, 0) == KR_INVALID_REGION && svc(SVC_MAP_PHYSICAL, UINT64_MAX - 0xfff, PAGE, 0) == KR_INVALID_REGION);
    CHECK(svc(SVC_MAP_PHYSICAL, a, 2 * PAGE, 0) == 0 && g_mapped_pages == 2 && g_host_pages == 1);
    memset(at(a), 0xa1, 2 * PAGE);
    CHECK(svc(SVC_UNMAP_PHYSICAL, a, PAGE, 0) == 0 && at(a)[0] == 0 && at(a)[PAGE] == 0xa1 && g_told == a && g_told_size == PAGE && g_told_byte == 0xa1);
    CHECK(svc(SVC_UNMAP_PHYSICAL, a + PAGE, PAGE, 0) == 0 && !readable(a) && !g_mapped_pages && !g_host_pages);
    CHECK(svc(SVC_MAP_PHYSICAL, a + PAGE, PAGE, 0) == 0 && at(a)[PAGE] == 0);
    svc(SVC_UNMAP_PHYSICAL, a, host, 0);
    static uint8_t model[PAGES];   // each page's: 0 not mapped, else what was written to it
    int wrong = 0;
    srand(1);
    for (int i = 1; i <= 5000; i++) {
        size_t from = (size_t)rand() % PAGES, n = 1 + (size_t)rand() % (PAGES - from) % 40;
        bool map = rand() % 2;
        svc(map ? SVC_MAP_PHYSICAL : SVC_UNMAP_PHYSICAL, a + from * PAGE, n * PAGE, 0);
        for (size_t p = from; p < from + n; p++) {
            if (map) wrong += at(a)[p * PAGE + 9] != model[p];
            model[p] = map ? (uint8_t)(1 + i % 255) : 0;
            if (map) at(a)[p * PAGE + 9] = model[p];
        }
        if (i % 500) continue;
        size_t mapped = 0, hosts = 0;
        for (size_t h = 0; h < PAGES; h += host / PAGE) {
            size_t used = 0;
            for (size_t p = h; p < h + host / PAGE; p++) used += model[p] != 0;
            mapped += used;
            hosts += used != 0;
            wrong += readable(a + h * PAGE) != (used != 0);
        }
        wrong += mapped != g_mapped_pages || hosts != g_host_pages;
    }
    CHECK(!wrong);
    svc(SVC_UNMAP_PHYSICAL, a, PAGES * PAGE, 0);
    uint64_t all = k_pool & ~0xfffull;
    CHECK(svc(SVC_MAP_PHYSICAL, a, all, 0) == 0 && svc(SVC_MAP_PHYSICAL, a, PAGE, 0) == 0 && svc(SVC_MAP_PHYSICAL, a + all, PAGE, 0) == KR_LIMIT_REACHED);
    svc(SVC_UNMAP_PHYSICAL, a, all, 0);
}

static _Atomic int g_wrong;
static void *neighbour(void *arg) {   // two stacks that share a host page, mapped and unmapped on two threads
    uint64_t me = (uint64_t)arg, to = g_stacks.base + 0x40000 + (me ? 0x5000 : 0), n = me ? 0x3000 : 0x5000;
    uint8_t *from = calloc(1, n);
    for (int i = 0; i < 2000; i++) {
        memset(from, (int)(me * 64) + i % 64, n);
        g_wrong += svc(SVC_MAP_MEMORY, to, (uint64_t)from, n) != 0;
        g_wrong += at(to)[0] != from[0] || at(to)[n - 1] != from[0];
        memory_info m;
        g_wrong += svc(SVC_QUERY_MEMORY, (uint64_t)&m, 0, to + 8) || m.base != to || m.size != n || m.state != MEMORY_STACK;
        g_wrong += svc(SVC_UNMAP_MEMORY, to, (uint64_t)from, n) != 0;
    }
    free(from);
    return NULL;
}
static void stacks(void) {
    static uint8_t source[0x5000];
    uint64_t to = g_stacks.base + 0x10000, from = (uint64_t)source;
    memset(source, 7, sizeof source);
    CHECK(svc(SVC_MAP_MEMORY, to, from, sizeof source) == 0 && at(to)[0x4fff] == 7 && svc(SVC_MAP_MEMORY, to, from, 0x1000) == KR_INVALID_REGION);
    at(to)[5] = 9;
    CHECK(svc(SVC_UNMAP_MEMORY, to, from, 0x1000) == KR_INVALID_CURRENT_MEMORY);
    CHECK(svc(SVC_UNMAP_MEMORY, to, from, sizeof source) == 0 && source[5] == 9 && !readable(to));
    CHECK(svc(SVC_MAP_MEMORY, to, from, 0x1000) == 0 && svc(SVC_MAP_MEMORY, to + 0x4000, from, 0x1000) == 0 && svc(SVC_UNMAP_MEMORY, to, from, 0x1000) == 0);
    CHECK(svc(SVC_UNMAP_MEMORY, to + 0x4000, from, 0x1000) == 0);
    pthread_t t[2];
    for (uint64_t i = 0; i < 2; i++) pthread_create(&t[i], NULL, neighbour, (void *)i);
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    CHECK(!g_wrong && !readable(g_stacks.base + 0x44000));
}

static void heap(void) {
    CHECK(svc(SVC_SET_HEAP_SIZE, 0, 1, 0) == KR_INVALID_SIZE && svc(SVC_SET_HEAP_SIZE, 0, MB(4098), 0) == KR_INVALID_SIZE);
    CHECK(svc(SVC_SET_HEAP_SIZE, 0, MB(4), 0) == 0 && g_value == g_heap.base);
    uint64_t second = g_heap.base + MB(2);
    *at(second) = *at(g_heap.base) = 5;
    memory_info m;
    CHECK(svc(SVC_QUERY_MEMORY, (uint64_t)&m, 0, second) == 0 && m.base == g_heap.base && m.size == MB(4) && m.state == MEMORY_HEAP && m.permission == 3);
    CHECK(svc(SVC_MAP_MEMORY, g_stacks.base, second, 0x1000) == 0 && svc(SVC_SET_HEAP_SIZE, 0, MB(2), 0) == KR_INVALID_CURRENT_MEMORY);
    CHECK(svc(SVC_UNMAP_MEMORY, g_stacks.base, second, 0x1000) == 0 && svc(SVC_SET_HEAP_SIZE, 0, MB(2), 0) == 0 && g_told == second && !readable(second));
    CHECK(svc(SVC_SET_HEAP_SIZE, 0, MB(4), 0) == 0 && *at(second) == 0 && *at(g_heap.base) == 5 && svc(SVC_SET_HEAP_SIZE, 0, 0, 0) == 0);
    CHECK(svc(SVC_QUERY_MEMORY, (uint64_t)&m, 0, (uint64_t)&m) == 0 && m.state == MEMORY_STACK && m.base <= (uint64_t)&m && m.base + m.size > (uint64_t)&m);
    CHECK(svc(SVC_QUERY_MEMORY, (uint64_t)&m, 0, g_space.base) == 0 && m.state == MEMORY_FREE && m.base == g_space.base && m.base + m.size == g_heap.base);
}

static int doubled(uint64_t *regs) { regs[0] *= 2; return 1; }
static void queries(void) {
    CHECK(info(INFO_PRIORITIES, 0, 0) == 0 && g_value == 0x0ffffffff0000000);   // 28-59
    CHECK(info(INFO_RANDOM, 0, 3) == 0);
    uint64_t random = g_value;
    CHECK(info(INFO_RANDOM, 0, 3) == 0 && g_value == random && info(INFO_RANDOM, 0, 4) == KR_INVALID_COMBINATION && info(INFO_RANDOM, 1, 0) == KR_INVALID_HANDLE);
    CHECK(info(INFO_TOTAL_MEMORY, 0, 0) == 0 && g_value == k_pool + dm_game.npdm_sysres && info(INFO_FREE_THREADS, 0, 0) == 0 && g_value == 28);
    CHECK(info(9999, 0, 0) == KR_INVALID_ENUM && svc(SVC_GET_SYSTEM_TICK, 0, 0, 0) == 0 && g_value == 12);
    CHECK(svc(SVC_SET_PERMISSION, 0x1001, 0x1000, 3) == KR_INVALID_ADDRESS && svc(SVC_SET_PERMISSION, 0x1000, 0x1000, 2) == KR_INVALID_PERMISSION);
    dm_host_call_register(0x81, doubled);
    CHECK(svc(0x81, 21, 0, 0) == 42);
}

static bool writable(uint64_t a) {
    volatile bool ok = false;
    g_probing = true;
    if (!sigsetjmp(g_back, 1)) { *(volatile uint8_t *)a = 1; ok = true; }
    g_probing = false;
    return ok;
}
static void rodata(void) {   // the loader's: only pages wholly inside [0x5000, 0x19000) are sealed
    uint8_t *m = mmap(NULL, 0x20000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    uint64_t from, to, a = (uint64_t)m;
    CHECK(!dm_rodata_seal(m, 0x5000, 0x5000, 0x19000, 0x1C000, &from, &to) && from == 0x8000 && to == 0x18000);
    CHECK(writable(a + 0x7ff8) && !writable(a + 0x8000) && !writable(a + 0x17ff8) && writable(a + 0x18000) && readable(a + 0x8000));
}

int main(void) {
    signal(SIGBUS, on_fault);
    signal(SIGSEGV, on_fault);
    svc_reserve_early();
    dm_guest_unmap_register(told);
    physical();
    stacks();
    heap();
    queries();
    rodata();
    printf("t_memory: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
