#include "uniforms.h"
#include "../nvn_backend.h"
#include "core.h"
#include <string.h>

typedef struct { const uint8_t *src; uint64_t dst, n; } copy_t;
enum { MAX_COPIES = 4096, KEPT = 16 };
typedef struct { copy_t copy[MAX_COPIES]; int n; uint64_t fence; } submission;   // the copies of one submission, in order
static submission g_sub[KEPT];   // the submission being recorded and those before it, whose copies may not have run yet
static unsigned g_now;

static bool overlaps(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) { return a < b + bn && b < a + an; }
static bool touches(const copy_t *c, uint64_t at, uint64_t n) { return overlaps(at, n, c->dst, c->n) || overlaps(at, n, (uint64_t)(uintptr_t)c->src, c->n); }

static void wait_for(submission *s) { while (s->n && !mtl_wait(s->fence, UINT64_MAX)) {} s->n = 0; }
// Copies of earlier submissions to or from the range have run once this returns. Rare: a game leaves what the GPU still works on alone
static void settle(uint64_t at, uint64_t n) {
    for (int k = 1; k < KEPT; k++) {
        submission *s = &g_sub[(g_now + (unsigned)k) % KEPT];
        for (int i = 0; i < s->n; i++) if (touches(&s->copy[i], at, n)) { wait_for(s); break; }
    }
}

void un_begin(void) {
    g_sub[g_now % KEPT].fence = mtl_last_fence(); g_now++;
    wait_for(&g_sub[g_now % KEPT]);
}

bool un_update(uint64_t dst, const void *data, uint64_t n) {
    const submission *s = &g_sub[g_now % KEPT];
    for (int i = 0; i < s->n; i++) if (touches(&s->copy[i], dst, n)) return false;
    settle(dst, n); memcpy((void *)(uintptr_t)dst, data, n);
    return true;
}

void un_copied(const void *src, uint64_t dst, uint64_t n) {
    submission *s = &g_sub[g_now % KEPT];
    if (s->n == MAX_COPIES) { RED_ONCE("more than %d buffer copies in a submission: later uniform reads may miss one", MAX_COPIES); return; }
    s->copy[s->n++] = (copy_t){src, dst, n};
}

void un_read(uint64_t addr, uint64_t n, void *out) {
    settle(addr, n); memcpy(out, (const void *)(uintptr_t)addr, n);
    const submission *s = &g_sub[g_now % KEPT];
    for (int i = 0; i < s->n; i++) {
        const copy_t *c = &s->copy[i]; if (!overlaps(addr, n, c->dst, c->n)) continue;
        uint64_t lo = addr > c->dst ? addr : c->dst, hi = addr + n < c->dst + c->n ? addr + n : c->dst + c->n;
        memcpy((uint8_t *)out + (lo - addr), c->src + (lo - c->dst), hi - lo);
    }
}
