// Memory pools. A pool's range becomes device memory mapped there (VK_EXT_map_memory_placed) with one buffer over it; what the pages held is kept.
// The game makes and drops a pool of 16-34 MB for each texture it shows, so work is saved twice: pages never written are not copied in, and a dropped
// pool stays mapped (its range is the game's again) until the game unmaps the memory, a new pool takes it, or 256 MB of dropped pools are held.
#include "vk.h"
#include "../../../host/plat.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct { uintptr_t lo, hi; VkBuffer buf; VkDeviceMemory mem; bool dropped; } placed_t;
enum { MAX_POOLS = 1024 };
static const uint64_t k_dropped_max = 256u << 20;
static placed_t g_pools[MAX_POOLS];   // dropped ones oldest first
static int g_n;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static placed_t take_locked(int i) {
    placed_t p = g_pools[i];
    memmove(&g_pools[i], &g_pools[i + 1], (size_t)(--g_n - i) * sizeof p);
    return p;
}
static void put_locked(placed_t p) {
    if (g_n == MAX_POOLS) VDIE("more than %d memory pools", MAX_POOLS);
    g_pools[g_n++] = p;
}

// ---------- The pages' content ----------
// Which pages have been written: present or swapped out in /proc/self/pagemap. The others read zero, as new device memory does
static uint8_t *pages_written(uintptr_t lo, size_t pages, size_t page) {
    uint8_t *written = malloc(pages);
    uint64_t *map = malloc(pages * sizeof *map);
    int fd = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    size_t n = pages * sizeof *map;
    if (!written || !map) VDIE("no memory");
    bool known = fd >= 0 && pread(fd, map, n, (off_t)(lo / page * sizeof *map)) == (ssize_t)n;
    for (size_t i = 0; i < pages; i++) written[i] = !known || map[i] >> 62;
    if (fd >= 0) close(fd);
    free(map);
    return written;
}
static void copy_pages(uint8_t *dst, const uint8_t *src, const uint8_t *written, size_t pages, size_t page) {
    for (size_t i = 0; i < pages; i++)
        if (written[i]) memcpy(dst + i * page, src + i * page, page);
}
static void *anonymous(size_t n) {
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) VDIE("no room to keep a pool's %zu bytes", n);
    return p;
}

// ---------- Mapping ----------
static void map_placed(VkDeviceMemory mem, void *at) {
    VkMemoryMapPlacedInfoEXT place = {VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT, .pPlacedAddress = at};
    VkMemoryMapInfoKHR mi = {VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR, &place, .flags = VK_MEMORY_MAP_PLACED_BIT_EXT, .memory = mem, .size = VK_WHOLE_SIZE};
    void *got = NULL;
    VK(V.map2(V.dev, &mi, &got));
    if (got != at) VDIE("a pool at %p was mapped at %p", at, got);
}
// Unmaps a dropped pool, with the GPU idle: freed while another submission ran, a pool once lost part of its content. Freeing the memory takes the
// range's mapping with it, so the range is given back after: with its content, or as inaccessible pages when the game is about to unmap it
static void pool_free(const placed_t *p, bool keep_content) {
    size_t size = p->hi - p->lo;
    void *at = (void *)p->lo, *kept = keep_content ? anonymous(size) : NULL, *back;
    mtl_finish();
    if (kept) memcpy(kept, at, size);
    VkMemoryUnmapInfoKHR ui = {VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR, .flags = V.unmap_flags, .memory = p->mem};
    VK(V.unmap2(V.dev, &ui));
    vkDestroyBuffer(V.dev, p->buf, NULL);
    vkFreeMemory(V.dev, p->mem, NULL);
    if (kept) back = mremap(kept, size, size, MREMAP_MAYMOVE | MREMAP_FIXED, at);
    else back = mmap(at, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (back != at) VDIE("the range of pool %p could not be given back: %s", at, strerror(errno));
}
// Frees the dropped pools that [lo, hi) touches; unmapping: the game gives that memory back, so a pool wholly inside it keeps nothing
static void free_dropped(uintptr_t lo, uintptr_t hi, bool unmapping) {
    for (;;) {
        pthread_mutex_lock(&g_mu);
        int i = 0;
        while (i < g_n && !(g_pools[i].dropped && g_pools[i].lo < hi && lo < g_pools[i].hi)) i++;
        bool found = i < g_n;
        placed_t p = found ? take_locked(i) : (placed_t){0};
        pthread_mutex_unlock(&g_mu);
        if (!found) return;
        pool_free(&p, !(unmapping && lo <= p.lo && p.hi <= hi));
    }
}
static void on_unmap(void *at, size_t n) { free_dropped((uintptr_t)at, (uintptr_t)at + n, true); }
static void on_unmap_register(void) { dm_guest_unmap_register(on_unmap); }

void mtl_pool_add(const void *mem, uint64_t size) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    vk_init();
    pthread_once(&once, on_unmap_register);
    uintptr_t lo = (uintptr_t)mem;
    size_t page = dm_page_size(), pages = size / page;
    if (lo % page || size % page) VDIE("pool %p + %#llx is not whole pages", mem, (unsigned long long)size);
    free_dropped(lo, lo + size, false);
    placed_t p = {.lo = lo, .hi = lo + size};
    VkMemoryRequirements rq;
    p.buf = vk_buffer(size, &rq);
    if (rq.size != size) VDIE("pool %p: a buffer of %#llx bytes needs %#llx, past the pool's end", mem, (unsigned long long)size, (unsigned long long)rq.size);
    if (!(p.mem = vk_alloc(size, vk_host_type(rq.memoryTypeBits), NULL))) VDIE("pool %p: %llu MB of device memory refused", mem, (unsigned long long)(size >> 20));
    VK(vkBindBufferMemory(V.dev, p.buf, p.mem, 0));
    uint8_t *written = pages_written(lo, pages, page), *kept = anonymous(size);
    copy_pages(kept, mem, written, pages, page);
    map_placed(p.mem, (void *)lo);
    copy_pages((uint8_t *)lo, kept, written, pages, page);
    munmap(kept, size);
    free(written);
    pthread_mutex_lock(&g_mu);
    put_locked(p);
    pthread_mutex_unlock(&g_mu);
}
static bool oldest_past_the_cap(placed_t *p) {
    uint64_t held = 0;
    int first = -1, n = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_n; i++) {
        if (!g_pools[i].dropped) continue;
        if (!n++) first = i;
        held += g_pools[i].hi - g_pools[i].lo;
    }
    bool past = n > 1 && held > k_dropped_max;
    if (past) *p = take_locked(first);
    pthread_mutex_unlock(&g_mu);
    return past;
}
void mtl_pool_del(const void *mem) {
    pthread_mutex_lock(&g_mu);
    int i = 0;
    while (i < g_n && (g_pools[i].dropped || g_pools[i].lo != (uintptr_t)mem)) i++;
    if (i < g_n) {
        placed_t p = take_locked(i);
        p.dropped = true;
        put_locked(p);
    }
    pthread_mutex_unlock(&g_mu);
    for (placed_t old; oldest_past_the_cap(&old);) pool_free(&old, true);
}

bool vk_addr(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off) {
    bool found = false;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_n && !found; i++) {
        const placed_t *p = &g_pools[i];
        if (p->dropped || addr < p->lo || addr >= p->hi || len > p->hi - addr) continue;
        *buf = p->buf;
        *off = addr - p->lo;
        found = true;
    }
    pthread_mutex_unlock(&g_mu);
    return found;
}
bool mtl_pool_has(uint64_t addr, uint64_t len) {
    VkBuffer buf;
    VkDeviceSize off;
    return vk_addr(addr, len, &buf, &off);
}
