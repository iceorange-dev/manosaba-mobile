#include "uniforms.h"
#include "core.h"
#include <string.h>

typedef struct { const uint8_t *src; uint64_t dst, n; } copy_t;
enum { MAX_COPIES = 4096 };
static copy_t g_copy[MAX_COPIES];
static int g_ncopy;

static bool overlaps(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) { return a < b + bn && b < a + an; }

void un_begin(void) { g_ncopy = 0; }

bool un_update(uint64_t dst, const void *data, uint64_t n) {
    for (int i = 0; i < g_ncopy; i++)
        if (overlaps(dst, n, g_copy[i].dst, g_copy[i].n) || overlaps(dst, n, (uint64_t)(uintptr_t)g_copy[i].src, g_copy[i].n)) return false;
    memcpy((void *)(uintptr_t)dst, data, n);
    return true;
}

void un_copied(const void *src, uint64_t dst, uint64_t n) {
    if (g_ncopy == MAX_COPIES) { RED_ONCE("more than %d buffer copies in a submission: later uniform reads may miss one", MAX_COPIES); return; }
    g_copy[g_ncopy++] = (copy_t){src, dst, n};
}

void un_read(uint64_t addr, uint64_t n, void *out) {
    memcpy(out, (const void *)(uintptr_t)addr, n);
    for (int i = 0; i < g_ncopy; i++) {
        const copy_t *c = &g_copy[i]; if (!overlaps(addr, n, c->dst, c->n)) continue;
        uint64_t lo = addr > c->dst ? addr : c->dst, hi = addr + n < c->dst + c->n ? addr + n : c->dst + c->n;
        memcpy((uint8_t *)out + (lo - addr), c->src + (lo - c->dst), hi - lo);
    }
}
