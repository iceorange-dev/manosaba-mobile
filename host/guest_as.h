// Where the guest's address space goes: the lowest free gap of this process from 4 GiB that holds it, 2 MiB aligned, below 2^39 (the Switch's
// address space; a guest pointer above it is not one the game expects).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "plat.h"

#define AS_LIMIT (1ull << 39)
#define AS_FROM (1ull << 32)
typedef struct { uint64_t lo, hi; } as_gap;

// The lowest gap holding the largest size from want down to least in steps of step: 1 and *at / *size, else 0
static inline int as_pick(const as_gap *g, int n, uint64_t want, uint64_t least, uint64_t step, uint64_t align, uint64_t *at, uint64_t *size) {
    for (uint64_t s = want; s >= least && s > 0; s = s > step ? s - step : 0) {
        for (int i = 0; i < n; i++) {
            uint64_t lo = g[i].lo > AS_FROM ? g[i].lo : AS_FROM, hi = g[i].hi < AS_LIMIT ? g[i].hi : AS_LIMIT;
            lo = (lo + align - 1) & ~(align - 1);
            if (hi > lo && hi - lo >= s) { *at = lo; *size = s; return 1; }
        }
    }
    return 0;
}
// This process's free gaps in [from, end), sorted; how many
static inline int as_gaps(as_gap *out, int max, uint64_t from, uint64_t end) {
    int n = 0; uint64_t prev = from;
    while (n < max) {
        uint64_t at = prev, size = 0; int readable, more = dm_mem_region(&at, &size, &readable);
        if (!more) at = end;
        if (at > prev) out[n++] = (as_gap){prev, at};
        if (!more || at + size >= end) break;
        prev = at + size;
    }
    return n;
}
static inline void *as_reserve_at(uint64_t at, uint64_t size) { return dm_reserve_at(at, size); }
static inline void as_log_gaps(FILE *f, const as_gap *g, int n) {   // those of 256 MiB and more
    for (int i = 0; i < n; i++) if (g[i].hi - g[i].lo >= (256ull << 20))
        fprintf(f, "[dm] guest address space: free %#llx..%#llx (%llu MB)\n", (unsigned long long)g[i].lo, (unsigned long long)g[i].hi,
            (unsigned long long)((g[i].hi - g[i].lo) >> 20));
}
