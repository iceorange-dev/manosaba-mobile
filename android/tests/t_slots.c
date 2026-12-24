// slots.c: a thread's block is where the rewritten code and the assembly read it (tpidr_el0 + 16, then slot * 8), each thread has its own, one without
// reads NULL
#include "slots.h"
#include "check.h"

static dm_slot g_a, g_b;
static void *other(void *result) {
    void **out = result; out[0] = dm_slot_get(g_a); dm_slot_set(g_a, (void *)0xb0b); out[1] = dm_slot_get(g_a); out[2] = (void *)(uintptr_t)dm_slot_base();
    return NULL;
}
int main(void) {
    CHECK(!dm_slot_create(&g_a) && !dm_slot_create(&g_b) && g_a == 1 && g_b == 2, "slots are numbered from 1");
    CHECK(!dm_slot_base() && !dm_slot_get(g_a), "no block before the first set");
    dm_slot_set(g_a, (void *)0xa11); dm_slot_set(g_b, (void *)0xb22);
    void **block = (void **)(uintptr_t)dm_slot_base(), *seen[3]; uint64_t tp; __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    CHECK(block == ((void ***)tp)[2] && block[g_a] == (void *)0xa11 && block[g_b] == (void *)0xb22, "the block is in TLS_SLOT_APP, slot k its word k");
    pthread_t th; pthread_create(&th, NULL, other, seen); pthread_join(th, NULL);
    CHECK(!seen[0] && seen[1] == (void *)0xb0b && seen[2] != (void *)block && dm_slot_get(g_a) == (void *)0xa11, "another thread has its own block");
    int made = 2; for (dm_slot k; !dm_slot_create(&k);) made++;
    CHECK(made == 63, "63 slots in all (%d)", made);
    return done();
}
