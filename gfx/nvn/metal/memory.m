// The game's memory pools as zero-copy buffers: GPU addresses are the CPU's
#include "metal.h"
#include <unistd.h>

typedef struct { uintptr_t lo, hi, base; const void *key; void *buf; } pool_ent;   // buf: retained id<MTLBuffer> over the pool's pages, made at first use
enum { MAX_POOLS = 1024 };
static pool_ent g_pools[MAX_POOLS];
static int g_npool;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

void mtl_pool_add(const void *mem, uint64_t size) {
    pthread_mutex_lock(&g_mu);
    if (g_npool == MAX_POOLS) die("more than %d memory pools", MAX_POOLS);
    uintptr_t lo = (uintptr_t)mem; g_pools[g_npool++] = (pool_ent){lo, lo + size, lo & ~(uintptr_t)(getpagesize() - 1), mem, NULL};
    pthread_mutex_unlock(&g_mu);
}
void mtl_pool_del(const void *mem) {
    id gone = nil;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_npool; i++) if (g_pools[i].key == mem) { gone = CFBridgingRelease(g_pools[i].buf); g_pools[i] = g_pools[--g_npool]; break; }
    pthread_mutex_unlock(&g_mu);
    retire(gone);
}

static pool_ent *find(uint64_t addr, uint64_t len) {   // g_mu held
    for (int i = g_npool; i-- > 0;) if (addr >= g_pools[i].lo && addr + len <= g_pools[i].hi) return &g_pools[i];
    return NULL;
}

id<MTLBuffer> memory_buffer(uint64_t addr, uint64_t len, NSUInteger *off) {
    pthread_mutex_lock(&g_mu);
    pool_ent *p = find(addr, len);
    if (p && !p->buf) {
        uintptr_t page = (uintptr_t)getpagesize(), end = (p->hi + page - 1) & ~(page - 1);
        p->buf = (void *)CFBridgingRetain([g_dev newBufferWithBytesNoCopy:(void *)p->base length:end - p->base options:MTLResourceStorageModeShared deallocator:nil]);
        if (!p->buf) die("no GPU buffer over the memory pool %#lx+%#lx", (unsigned long)p->lo, (unsigned long)(p->hi - p->lo));
    }
    id<MTLBuffer> b = p ? (__bridge id<MTLBuffer>)p->buf : nil; if (p) *off = addr - p->base;
    pthread_mutex_unlock(&g_mu);
    if (!b) RED_ONCE("GPU address %#llx+%#llx is in no memory pool", (unsigned long long)addr, (unsigned long long)len);
    return b;
}
