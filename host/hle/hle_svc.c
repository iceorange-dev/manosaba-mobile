// Kernel calls about memory and the process: the address space the SDK runtime expects, the heap, thread stacks, physical memory, queries. Registers as
// in the public Horizon ABI: arguments in x0.., the result in w0, values in x1..
#include "hle_local.h"
#include "game.h"
#include "guest_as.h"
#include "plat.h"
#include <TargetConditionals.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>

#define MB(n) ((uint64_t)(n) << 20)
enum { GUEST_PAGE = 0x1000 };
static uint64_t round_down(uint64_t a, uint64_t unit) { return a & ~(unit - 1); }
static uint64_t round_up(uint64_t a, uint64_t unit) { return round_down(a + unit - 1, unit); }
static void set_access(uint64_t from, uint64_t to, int protection) {
    if (mprotect((void *)from, to - from, protection)) die("guest memory %#llx..%#llx: mprotect, errno %d", from, to, errno);
}
static void replace_fresh(uint64_t from, uint64_t to) {   // new pages, not accessible: they read zero once they are
    if (mmap((void *)from, to - from, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED)
        die("guest memory %#llx..%#llx: mmap, errno %d", from, to, errno);
}

// ---------- The address space: one reservation, divided as Horizon does ----------
// Unity never sets a heap: its memory comes from the alias region, a 64 GB one on the console. Reserving takes address space, not memory
typedef struct { uint64_t base, size; } region;
static region g_space, g_alias, g_stacks, g_heap;   // [256 MB unused | alias | stacks | heap]
static uint64_t g_heap_size;                        // the part of the heap region in use
static bool inside(const region *r, uint64_t a, uint64_t n) { return a >= r->base && n <= r->size && a - r->base <= r->size - n; }

static bool reserve_in_gap(uint64_t want, uint64_t least) {   // the lowest free gap that ends below 2^39, where the console's addresses end
    static as_gap gaps[1024];
    uint64_t at, size;
    int n = as_gaps(gaps, 1024, AS_FROM, AS_LIMIT);
    if (!as_pick(gaps, n, want, least, MB(256), MB(2), &at, &size) || !as_reserve_at(at, size)) return false;
    g_space = (region){at, size};
    return true;
}
static bool reserve_anywhere(uint64_t want, uint64_t least) {
    for (uint64_t size = want; size >= least; size -= MB(256)) {
        void *p = mmap(NULL, size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED) continue;
        g_space = (region){(uint64_t)p, size};
        if (g_space.base + size <= AS_LIMIT) return true;
        munmap(p, size);
        return false;
    }
    return false;
}
// iOS gives an app a contiguous range that depends on the device and on the entitlements a free account can sign: there the reservation comes first in
// main(), before UIKit and Metal map theirs, and shrinks to what the game needs
void svc_reserve_early(void) {
    if (g_space.base) return;
    uint64_t heap = MB(dm_game.guest_heap_mb), want = MB(TARGET_OS_IPHONE ? 6144 : 12288), least = TARGET_OS_IPHONE ? MB(512 + 1536) + heap : want;
    bool done = TARGET_OS_IPHONE && reserve_in_gap(want, least);
    if (!done && !reserve_anywhere(want, least) && !reserve_in_gap(want, least)) die("no free address space for the game: it needs %llu MB", least >> 20);
    g_alias = (region){g_space.base + MB(256), TARGET_OS_IPHONE ? g_space.size - MB(512) - heap : MB(4096)};
    g_stacks = (region){g_alias.base + g_alias.size, MB(256)};
    g_heap.base = g_stacks.base + g_stacks.size;
    g_heap.size = g_space.base + g_space.size - g_heap.base;
    LOG("guest memory at %#llx: %llu MB, %llu of them the alias region", g_space.base, g_space.size >> 20, g_alias.size >> 20);
}
void svc_guest_range(uint8_t **base, size_t *size) { *base = (uint8_t *)g_space.base; *size = g_space.size; }
void svc_guest_layout(uint8_t **alias, size_t *alias_n, uint8_t **stack, size_t *stack_n, uint8_t **heap, size_t *heap_n) {
    *alias = (uint8_t *)g_alias.base; *alias_n = g_alias.size;
    *stack = (uint8_t *)g_stacks.base; *stack_n = g_stacks.size;
    *heap = (uint8_t *)g_heap.base; *heap_n = g_heap.size;
}

static uint64_t images_size(void) {
    uint64_t n = 0;
    for (int i = 0; i < g_nmod; i++) n += g_mod[i].size;
    return round_up(n, MB(2));
}
static const uint64_t k_pool = 0xCD500000 + MB(512);   // what the game may use: the console's 3285 MB for an application, and half a GB more

// The graphics backend hears of memory about to be given back, its content still there
static void (*g_before_unmap)(void *addr, size_t len);
void dm_guest_unmap_register(void (*fn)(void *addr, size_t len)) { g_before_unmap = fn; }
static void before_unmap(uint64_t a, uint64_t n) { if (g_before_unmap) g_before_unmap((void *)a, n); }

// ---------- Physical memory in the alias region ----------
// Horizon maps 4 KB pages, the host's are 16 KB on Apple silicon: a host page is accessible while any of its 4 KB pages is mapped. An unmapped one is
// zeroed while its host page stays, and a host page with none left becomes a fresh one, as mapping always gives zeros
static uint8_t *g_mapped;                         // for each host page of the region the 4 KB pages mapped in it, a bit each
static size_t g_mapped_pages, g_host_pages;       // 4 KB pages mapped; host pages with one of them
static pthread_mutex_t g_alias_lock = PTHREAD_MUTEX_INITIALIZER;
void dm_alias_stat(size_t *mapped_mb, size_t *host_mb) { *mapped_mb = g_mapped_pages >> 8; *host_mb = g_host_pages * dm_page_size() >> 20; }
static uint8_t pages_in(uint64_t host_page, uint64_t a, uint64_t end) {   // those of [a, end)
    uint8_t bits = 0;
    for (uint64_t p = host_page, bit = 1; p < host_page + dm_page_size(); p += GUEST_PAGE, bit <<= 1)
        if (p >= a && p < end) bits |= (uint8_t)bit;
    return bits;
}
static uint8_t *mapped_in(uint64_t host_page) { return &g_mapped[(host_page - g_alias.base) / dm_page_size()]; }

static Result map_physical(uint64_t a, uint64_t n) {
    uint64_t host = dm_page_size(), from = round_down(a, host), to = round_up(a + n, host), added = 0;
    for (uint64_t h = from; h < to; h += host) added += (unsigned)__builtin_popcount(pages_in(h, a, a + n) & ~*mapped_in(h));
    if ((g_mapped_pages + added) * GUEST_PAGE + images_size() + g_heap_size > k_pool) return KR_LIMIT_REACHED;
    set_access(from, to, PROT_READ | PROT_WRITE);
    for (uint64_t h = from; h < to; h += host) {
        uint8_t *mapped = mapped_in(h);
        g_host_pages += !*mapped;
        *mapped |= pages_in(h, a, a + n);
    }
    g_mapped_pages += added;
    return 0;
}
static Result unmap_physical(uint64_t a, uint64_t n) {
    uint64_t host = dm_page_size(), to = round_up(a + n, host), empty = round_down(a, host);   // [empty, h): host pages with nothing left
    for (uint64_t h = empty; h < to; h += host) {
        uint8_t *mapped = mapped_in(h), gone = *mapped & pages_in(h, a, a + n);
        g_mapped_pages -= (unsigned)__builtin_popcount(gone);
        g_host_pages -= gone && gone == *mapped;
        *mapped &= (uint8_t)~gone;
        if (!*mapped) continue;
        if (h > empty) replace_fresh(empty, h);
        empty = h + host;
        for (int k = 0; gone >> k; k++)
            if (gone >> k & 1) memset((void *)(h + (uint64_t)k * GUEST_PAGE), 0, GUEST_PAGE);
    }
    if (to > empty) replace_fresh(empty, to);
    return 0;
}
static Result physical_memory(uint64_t a, uint64_t n, bool map) {
    if (a % GUEST_PAGE) return KR_INVALID_ADDRESS;
    if (!n || n % GUEST_PAGE) return KR_INVALID_SIZE;
    if (!inside(&g_alias, a, n)) return KR_INVALID_REGION;
    if (!map) before_unmap(a, n);
    HOLD(&g_alias_lock);
    if (!g_mapped) g_mapped = calloc(g_alias.size / dm_page_size() + 1, 1);
    Result r = map ? map_physical(a, n) : unmap_physical(a, n);
    static int said;
    if (r && said++ < 8) LOG("[red] the game is out of memory: %llu KB more refused, %zu MB mapped", n >> 10, g_mapped_pages >> 8);
    return r;
}

// ---------- Thread stacks: the SDK moves them from the heap into the stack region ----------
enum { MAX_STACKS = 4096 };
typedef struct { region at; uint64_t source; } mapping;
static mapping g_map[MAX_STACKS];
static int g_maps;
static pthread_mutex_t g_map_lock = PTHREAD_MUTEX_INITIALIZER;   // over a whole call: two stacks can share a host page

static mapping *mapping_in(uint64_t a, uint64_t n) {
    for (mapping *m = g_map; m < g_map + g_maps; m++)
        if (a < m->at.base + m->at.size && m->at.base < a + n) return m;
    return NULL;
}
static Result map_memory(uint64_t to, uint64_t from, uint64_t n) {
    HOLD(&g_map_lock);
    if (!inside(&g_stacks, to, n) || mapping_in(to, n)) return KR_INVALID_REGION;
    if (g_maps == MAX_STACKS) die("more than %d mapped stacks", MAX_STACKS);
    set_access(round_down(to, dm_page_size()), round_up(to + n, dm_page_size()), PROT_READ | PROT_WRITE);
    memcpy((void *)to, (void *)from, n);   // a copy will do: Horizon makes the source inaccessible meanwhile
    g_map[g_maps++] = (mapping){{to, n}, from};
    return 0;
}
static Result unmap_memory(uint64_t to, uint64_t from, uint64_t n) {
    HOLD(&g_map_lock);
    mapping *m = mapping_in(to, n);
    if (!m || m->at.base != to || m->at.size != n || m->source != from) return KR_INVALID_CURRENT_MEMORY;
    memcpy((void *)from, (void *)to, n);
    *m = g_map[--g_maps];
    uint64_t host = dm_page_size();
    for (uint64_t h = round_down(to, host); h < to + n; h += host)   // given back, unless a neighbour's stack is on it too
        if (!mapping_in(h, host)) replace_fresh(h, h + host);
    return 0;
}

// ---------- Heap ----------
static bool heap_is_source(uint64_t from, uint64_t to) {   // of a stack mapped now
    for (int i = 0; i < g_maps; i++)
        if (g_map[i].source < to && from < g_map[i].source + g_map[i].at.size) return true;
    return false;
}
static Result set_heap_size(uint64_t size, uint64_t *base) {
    HOLD(&g_map_lock);
    if (size % MB(2) || size > MB(4096)) return KR_INVALID_SIZE;
    if (size > g_heap.size) return KR_OUT_OF_MEMORY;
    if (size + images_size() > k_pool) return KR_LIMIT_REACHED;
    uint64_t end = g_heap.base + g_heap_size, new_end = g_heap.base + size;
    if (size < g_heap_size) {
        if (heap_is_source(new_end, end)) return KR_INVALID_CURRENT_MEMORY;
        before_unmap(new_end, end - new_end);
        replace_fresh(new_end, end);
    } else if (size > g_heap_size) set_access(end, new_end, PROT_READ | PROT_WRITE);
    g_heap_size = size;
    *base = g_heap.base;
    return 0;
}

// ---------- Queries ----------
typedef enum { MEMORY_FREE = 0, MEMORY_CODE = 3, MEMORY_HEAP = 5, MEMORY_STACK = 0x0B } memory_state;
typedef struct { uint64_t base, size; uint32_t state, attribute, permission, ipc, device, _pad; } memory_info;
static memory_info block_of(region r, memory_state state) {
    static const uint32_t permission[] = {[MEMORY_FREE] = 0, [MEMORY_CODE] = 5, [MEMORY_HEAP] = 3, [MEMORY_STACK] = 3};
    return (memory_info){.base = r.base, .size = r.size, .state = state, .permission = permission[state]};
}
static region free_around(uint64_t a) {   // to the heap or the next mapping on each side
    uint64_t from = g_space.base, to = g_heap.base;
    if (a >= g_heap.base) { from = g_heap.base + g_heap_size; to = g_space.base + g_space.size; }
    for (int i = 0; i < g_maps; i++) {
        uint64_t start = g_map[i].at.base, end = start + g_map[i].at.size;
        if (end <= a && end > from) from = end;
        if (start > a && start < to) to = start;
    }
    return (region){from, to - from};
}
static memory_info query_memory(uint64_t a) {
    HOLD(&g_map_lock);
    if (inside(&(region){g_heap.base, g_heap_size}, a, 1)) return block_of((region){g_heap.base, g_heap_size}, MEMORY_HEAP);
    const mapping *m = mapping_in(a, 1);
    if (m) return block_of(m->at, MEMORY_STACK);
    if (inside(&g_space, a, 1)) return block_of(free_around(a), MEMORY_FREE);
    uint64_t low, high;   // the main thread runs on its host stack: the SDK takes the block sp is in for the thread's stack
    dm_thread_stack(&low, &high);
    if (a >= low && a < high) return block_of((region){low, high - low}, MEMORY_STACK);
    return block_of((region){round_down(a, GUEST_PAGE), GUEST_PAGE}, MEMORY_CODE);
}

enum {
    INFO_CORES, INFO_PRIORITIES, INFO_ALIAS_ADDRESS, INFO_ALIAS_SIZE, INFO_HEAP_ADDRESS, INFO_HEAP_SIZE, INFO_TOTAL_MEMORY, INFO_USED_MEMORY,
    INFO_DEBUGGER, INFO_RANDOM = 11, INFO_SPACE_ADDRESS, INFO_SPACE_SIZE, INFO_STACK_ADDRESS, INFO_STACK_SIZE, INFO_SYSTEM_TOTAL, INFO_SYSTEM_USED,
    INFO_PROGRAM, INFO_EXCEPTION_CONTEXT = 20, INFO_TOTAL_OWN, INFO_USED_OWN, INFO_IS_APPLICATION, INFO_FREE_THREADS, INFO_ALIAS_EXTRA = 28,
};
static uint64_t g_random[4];
static void random_init(void) { arc4random_buf(g_random, sizeof g_random); }
static Result random_info(uint64_t handle, uint64_t which, uint64_t *out) {   // four values for as long as the process runs
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (handle) return KR_INVALID_HANDLE;
    if (which > 3) return KR_INVALID_COMBINATION;
    pthread_once(&once, random_init);
    *out = g_random[which];
    return 0;
}
static Result get_info(uint64_t type, uint64_t handle, uint64_t which, uint64_t *out) {
    enum { MAX_THREADS = 128 };   // Unity starts no worker, and waits for it, when none is left
    static _Alignas(GUEST_PAGE) uint8_t exception_context[GUEST_PAGE];
    uint64_t own = g_heap_size + images_size(), system = dm_game.npdm_sysres, threads = (uint64_t)dm_live_threads();
    const struct { uint64_t type, value; } known[] = {
        {INFO_CORES, 7}, {INFO_PRIORITIES, (2ull << dm_game.npdm_prio_lo) - (1ull << dm_game.npdm_prio_hi)},
        {INFO_ALIAS_ADDRESS, g_alias.base}, {INFO_ALIAS_SIZE, g_alias.size}, {INFO_HEAP_ADDRESS, g_heap.base}, {INFO_HEAP_SIZE, g_heap.size},
        {INFO_SPACE_ADDRESS, g_space.base}, {INFO_SPACE_SIZE, g_space.size}, {INFO_STACK_ADDRESS, g_stacks.base}, {INFO_STACK_SIZE, g_stacks.size},
        {INFO_TOTAL_MEMORY, k_pool + system}, {INFO_USED_MEMORY, own + system}, {INFO_TOTAL_OWN, k_pool}, {INFO_USED_OWN, own},
        {INFO_SYSTEM_TOTAL, system}, {INFO_SYSTEM_USED, MB(4)}, {INFO_PROGRAM, dm_game.program_id}, {INFO_IS_APPLICATION, 1}, {INFO_DEBUGGER, 0},
        {INFO_EXCEPTION_CONTEXT, (uint64_t)exception_context}, {INFO_FREE_THREADS, threads < MAX_THREADS ? MAX_THREADS - threads : 0}, {INFO_ALIAS_EXTRA, 0},
    };
    if (type == INFO_RANDOM) return random_info(handle, which, out);
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (known[i].type == type) { *out = known[i].value; return 0; }
    *out = 0;
    return KR_INVALID_ENUM;
}

// ---------- An abort of the SDK ----------
static void print_place(const char *what, uint64_t a) {
    module_t *m = module_of((void *)a);
    LOG("%s %s+%#llx", what, m ? m->name : "?", m ? a - (uint64_t)m->base : a);
}
static void break_call(const uint64_t *regs, uint64_t pc) {
    bool only_a_notice = regs[0] & 0x80000000u;
    LOG("[red] the SDK stopped the program: reason %#llx, Result %#x", regs[0], regs[1] && regs[2] >= 4 ? *(uint32_t *)regs[1] : 0);
    print_place("  svc Break at", pc);
    print_place("  called from", regs[30]);
    const uint64_t *aborted_at = guest_sym("_ZN2nn4diag6detail24g_AbortImplReturnAddressE");
    if (aborted_at && *aborted_at) print_place("  abort called from", *aborted_at);
    dm_backtrace(regs[29]);
    if (!only_a_notice) _exit(42);
}

// The SDK's own allocator, run as it is: the game often does not look whether it got something
HLE_FORCE("_ZN2nn3mem17StandardAllocator8AllocateEmm", "the SDK's own, refusals logged", void *, mem_allocate, void *allocator, size_t size, size_t align) {
    static void *(*sdk)(void *, size_t, size_t);
    static _Atomic int said;
    if (!sdk) sdk = sdk_symbol("_ZN2nn3mem17StandardAllocator8AllocateEmm");
    void *p = sdk(allocator, size, align);
    if (!p && size && said++ < 8) LOG("[red] the game's allocator has no %zu bytes left (%zu MB mapped)", size, g_mapped_pages >> 8);
    return p;
}

// ---------- The calls ----------
// Host calls, svc 0x80-0xff: the game's hooks register a handler for the number a cut of the rewriter put in (games/<id>/rules.py)
enum { HOST_CALLS = 0x80 };
static int (*g_host_call[HOST_CALLS])(uint64_t *regs);
void dm_host_call_register(int number, int (*fn)(uint64_t *regs)) {
    if (number < HOST_CALLS || number > 0xff) die("host call %#x: not in 0x80-0xff", number);
    g_host_call[number - HOST_CALLS] = fn;
}

enum {
    SVC_SET_HEAP_SIZE = 0x01, SVC_SET_PERMISSION, SVC_SET_ATTRIBUTE, SVC_MAP_MEMORY, SVC_UNMAP_MEMORY, SVC_QUERY_MEMORY, SVC_GET_SYSTEM_TICK = 0x1E,
    SVC_BREAK = 0x26, SVC_OUTPUT_DEBUG_STRING, SVC_GET_INFO = 0x29, SVC_MAP_PHYSICAL = 0x2C, SVC_UNMAP_PHYSICAL,
};
static Result set_permission(uint64_t a, uint64_t n, uint32_t permission) {   // guest memory is readable and writable here, whatever is asked
    if (a % GUEST_PAGE) return KR_INVALID_ADDRESS;
    if (!n || n % GUEST_PAGE) return KR_INVALID_SIZE;
    return permission == 2 || permission > 3 ? KR_INVALID_PERMISSION : 0;
}
static void not_implemented(int number, uint64_t pc) {
    static bool said[0x80];
    if (said[number & 0x7f]) return;
    said[number & 0x7f] = true;
    LOG("[red] svc %#x is not implemented: returns success", number);
    print_place("  called at", pc);
}
static Result memory_call(int number, uint64_t *regs, uint64_t pc) {
    switch (number) {
    case SVC_SET_HEAP_SIZE: return set_heap_size(regs[1], &regs[1]);
    case SVC_MAP_MEMORY: return map_memory(regs[0], regs[1], regs[2]);
    case SVC_UNMAP_MEMORY: return unmap_memory(regs[0], regs[1], regs[2]);
    case SVC_QUERY_MEMORY: *(memory_info *)regs[0] = query_memory(regs[2]); regs[1] = 0; return 0;
    case SVC_SET_PERMISSION: return set_permission(regs[0], regs[1], (uint32_t)regs[2]);
    case SVC_SET_ATTRIBUTE: return 0;
    case SVC_MAP_PHYSICAL: return physical_memory(regs[0], regs[1], true);
    case SVC_UNMAP_PHYSICAL: return physical_memory(regs[0], regs[1], false);
    case SVC_GET_SYSTEM_TICK: regs[1] = guest_ns() * 12 / 625; return 0;
    case SVC_GET_INFO: return get_info(regs[1], regs[2], regs[3], &regs[1]);
    case SVC_OUTPUT_DEBUG_STRING: LOG("[guest] %.*s", (int)regs[1], (const char *)regs[0]); return 0;
    case SVC_BREAK: break_call(regs, pc); return 0;
    default: not_implemented(number, pc); return 0;
    }
}
uint64_t svc_dispatch(int number, uint64_t *regs, uint64_t pc) {
    svc_reserve_early();
    if (number >= HOST_CALLS) {
        int (*fn)(uint64_t *) = g_host_call[number - HOST_CALLS];
        if (!fn || !fn(regs)) die("host call %#x has no handler: the product's cuts and the game's hooks disagree", number);
    } else if (!svc_thread(number, regs)) regs[0] = memory_call(number, regs, pc);
    return regs[0];
}
