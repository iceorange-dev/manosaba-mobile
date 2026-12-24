// Host functions on a host stack of the calling guest thread (hstack.S): the thread slot that holds the stack's top, the wrappers the guest is given
// in place of host functions, and the record a thread inside a call leaves.
#include "dm.h"

enum { WRAPPERS = 2048 };        // = the .rept count in hstack.S
extern char dm_hthunks[];
void *dm_hthunk_fn[WRAPPERS];    // read by hstack.S
uint64_t dm_hstk_off;            // the slot's offset, read by hstack.S and entry.S
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

__attribute__((constructor)) static void make_slot(void) {   // (before any code that could call through a wrapper)
    dm_slot top; if (dm_slot_create(&top)) die("cannot create the host stack's slot");
    dm_hstk_off = (uint64_t)top * 8;
}

// The same function always gets the same wrapper: the game may compare the pointers it got
static void *wrapper(void *fn) {
    static uint16_t index[2 * WRAPPERS]; static unsigned made;   // function -> wrapper + 1, open addressing
    unsigned at = (unsigned)(((uint64_t)fn >> 2) * 0x9E3779B97F4A7C15ull >> 52);
    while (index[at] && dm_hthunk_fn[index[at] - 1] != fn) at = (at + 1) % (2 * WRAPPERS);
    if (!index[at]) {
        if (made == WRAPPERS) die("more than %d host functions", WRAPPERS);
        __atomic_store_n(&dm_hthunk_fn[made], fn, __ATOMIC_RELEASE);
        index[at] = (uint16_t)++made;
    }
    return dm_hthunks + (size_t)(index[at] - 1) * 8;
}
void *dm_hwrap(void *fn) {
    if (!fn) return NULL;
    pthread_mutex_lock(&g_mu); void *w = wrapper(fn); pthread_mutex_unlock(&g_mu);
    return w;
}
// A host vtable for the guest (hle_movie.c) with every entry wrapped, made once per table
void *const *dm_hwrap_vt(void *const *vt, int n) {
    enum { TABLES = 8 };
    static struct { void *const *from; void **to; } made[TABLES]; int i = 0;
    pthread_mutex_lock(&g_mu);
    while (i < TABLES && made[i].from && made[i].from != vt) i++;
    if (i == TABLES) die("more than %d host vtables", TABLES);
    if (!made[i].from) {
        made[i].from = vt; made[i].to = calloc((size_t)n, sizeof(void *));
        for (int k = 0; k < n; k++) made[i].to[k] = vt[k] ? wrapper(vt[k]) : NULL;
    }
    pthread_mutex_unlock(&g_mu);
    return (void *const *)made[i].to;
}

// The record (layout in hstack.S) of the call or gate that holds a thread's host stack, for a thread that is stopped; NULL when none does. tsd: the
// thread's slot block, top: its host stack's top, which the slot holds while the stack is free
const uint64_t *dm_hstack_record(uint64_t tsd, uint64_t top) {
    if (!tsd || !top || *(const volatile uint64_t *)(tsd + dm_hstk_off)) return NULL;
    return (const uint64_t *)(top - DM_HREC);
}
