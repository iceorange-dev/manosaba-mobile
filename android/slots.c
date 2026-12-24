// The thread slots on Android (host/slots.h): a block of words for each thread, its address in bionic's TLS_SLOT_APP (tpidr_el0 + 16), made by the
// thread's first dm_slot_set. Slot 0 is never handed out: a key page entry of 0 would read it.
#include "slots.h"
#include "dm.h"
#include <stdatomic.h>

enum { SLOTS = 64 };
static pthread_key_t g_key;
static void **tls_app(void) { void **tp; __asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp)); return tp + 2; }
static void on_exit_of_thread(void *block) { *tls_app() = NULL; free(block); }
static void init(void) { if (pthread_key_create(&g_key, on_exit_of_thread)) die("cannot create the thread slots' key"); }

int dm_slot_create(dm_slot *k) {
    static _Atomic dm_slot next = 1; dm_slot n = atomic_fetch_add(&next, 1);
    if (n >= SLOTS) return -1;
    *k = n; return 0;
}
void dm_slot_set(dm_slot k, const void *v) {
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, init);
    void **app = tls_app(); if (!k || k >= SLOTS) die("thread slot %lu outside the block", k);
    if (!*app) { if (!(*app = calloc(SLOTS, sizeof(void *)))) die("no memory for a thread's slots"); pthread_setspecific(g_key, *app); }
    ((const void **)*app)[k] = v;
}
