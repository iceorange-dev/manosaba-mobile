// A module's constants read-only after relocation, as on the console: a stray write faults at the writer. Only the pages wholly inside
// [ro_off, data_off) and below the key page: host pages are 16 KB, the segments 4 KB aligned, and a page shared with data must stay writable.
#pragma once
#include <stdint.h>
#include <sys/mman.h>
static inline int dm_rodata_seal(uint8_t *base, uint64_t text_end, uint64_t ro_off, uint64_t data_off, uint64_t key_page_off, uint64_t *lo,
    uint64_t *hi) {
    uint64_t a = (ro_off + 0x3FFF) & ~0x3FFFull, rx = (text_end + 0x3FFF) & ~0x3FFFull, b = data_off & ~0x3FFFull;
    if (a < rx) a = rx;
    if (key_page_off && b > key_page_off) b = key_page_off;
    *lo = a; *hi = b > a ? b : a;
    return b > a ? mprotect(base + a, b - a, PROT_READ) : 0;
}
