// link: host/runtime/plat_apple.c
#include <mach/mach.h>
#include <string.h>
#include "../guest_as.h"
#include "check.h"
#define G (1ull << 30)
#define M (1ull << 20)
int main(void) {
    static const struct { as_gap gaps[2]; uint64_t least, at, size; const char *what; } cases[] = {   // 6 GiB wanted; size 0: no place
        {{{4 * G, 12 * G}}, 4 * G, 4 * G, 6 * G, "at the gap's start"},
        {{{512 * M, 3840 * M}, {8 * G + 4096, 16 * G}}, 4 * G, 8 * G + 2 * M, 6 * G, "not below 4 GiB, and 2 MiB aligned"},
        {{{4 * G, 7 * G}, {10 * G, 20 * G}}, 2 * G, 10 * G, 6 * G, "all of it higher up before less lower down"},
        {{{4 * G, 9 * G - 100 * M}}, 4 * G, 4 * G, 4864 * M, "less, in steps of 256 MiB"},
        {{{4 * G, 7 * G}}, 4224 * M, 0, 0, "nothing under the least"},
        {{{AS_LIMIT - 2 * G, AS_LIMIT + 100 * G}}, 4 * G, 0, 0, "nothing past 2^39"}};
    uint64_t at, size; static as_gap gaps[4096];
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        int ok = as_pick(cases[i].gaps, 2, 6 * G, cases[i].least, 256 * M, 2 * M, &at, &size);
        CHECK(ok == (cases[i].size != 0) && (!ok || (at == cases[i].at && size == cases[i].size)), "%s: %#llx, %llu MiB", cases[i].what, at,
            size / M);
    }
    int n = as_gaps(gaps, 4096, AS_FROM, AS_LIMIT);
    for (int i = 0; i < n; i++) CHECK(gaps[i].hi > gaps[i].lo && (!i || gaps[i].lo > gaps[i - 1].hi), "gap %d of this process", i);
    CHECK(as_pick(gaps, n, 6 * G, 4 * G, 256 * M, 2 * M, &at, &size) && as_reserve_at(at, size) == (void *)at, "reserved where nothing is mapped");
    CHECK(!as_reserve_at(at, size), "not on top of a mapping");
    vm_deallocate(mach_task_self(), at, size);
    return checked();
}
