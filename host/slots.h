// Per-thread slots that assembly and the rewritten guest code read directly: the slot block's base plus slot * 8.
// Apple: pthread keys, at tpidrro_el0. Android keeps those out of reach: a block of our own in TLS_SLOT_APP (tpidr_el0 + 16), made by the thread's
// first dm_slot_set (android/slots.c); slots count from 1.
#pragma once
#include <pthread.h>
#include <stdint.h>
#ifdef __APPLE__
typedef pthread_key_t dm_slot;
static inline int dm_slot_create(dm_slot *k) { return pthread_key_create(k, NULL); }
static inline void dm_slot_set(dm_slot k, const void *v) { pthread_setspecific(k, v); }
static inline void *dm_slot_get(dm_slot k) { return pthread_getspecific(k); }
static inline uint64_t dm_slot_base(void) { uint64_t b; __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(b)); return b & ~7ull; }
#else
typedef unsigned long dm_slot;
int dm_slot_create(dm_slot *k);
void dm_slot_set(dm_slot k, const void *v);
static inline uint64_t dm_slot_base(void) { uint64_t tp; __asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp)); return ((const uint64_t *)tp)[2]; }
static inline void *dm_slot_get(dm_slot k) { uint64_t b = dm_slot_base(); return b ? ((void *const *)b)[k] : NULL; }
#endif
