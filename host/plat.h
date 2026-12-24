// What the host needs of the operating system beyond POSIX: runtime/plat_apple.c, android/plat_linux.c. Each function answers the same on both;
// where one cannot do something, its result says so.
#pragma once
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

size_t dm_page_size(void);
int dm_mem_read(void *dst, uint64_t src, size_t n);          // memory that may be unmapped: 1 when all n bytes were read, never a fault
int dm_mem_region(uint64_t *at, uint64_t *size, int *readable);   // the mapping at or above *at: 1, 0 past the last
void *dm_reserve_at(uint64_t at, uint64_t size);             // address space at exactly this place, NULL where something is mapped
void dm_thread_stack(uint64_t *lo, uint64_t *hi);            // the calling thread's
uint64_t dm_footprint(void);                                 // the memory the system charges the process with, 0 when unknown

int dm_clone_tree(const char *src, const char *dst);         // copy-on-write where the file system can; dst must not exist
int dm_rename_swap(const char *a, const char *b);            // exchanges two paths at once

void dm_after_ms(unsigned ms, void (*fn)(void));             // on a thread of its own
void dm_on_signal(int sig, void (*fn)(void));                // on an ordinary thread, not in a handler
void dm_attr_interactive(pthread_attr_t *a);                 // Apple's user-interactive class; elsewhere nothing
void dm_self_interactive(void);
int dm_self_deadline(uint64_t period_ns, uint64_t comp_ns);  // comp_ns of work each period_ns: 1 when the system took it

#ifdef __APPLE__
#include <dispatch/dispatch.h>
typedef dispatch_semaphore_t dm_sem;
static inline dm_sem dm_sem_new(void) { return dispatch_semaphore_create(0); }
static inline void dm_sem_post(dm_sem s) { dispatch_semaphore_signal(s); }
static inline int dm_sem_wait(dm_sem s, int64_t ns) {
    return dispatch_semaphore_wait(s, ns < 0 ? DISPATCH_TIME_FOREVER : dispatch_time(DISPATCH_TIME_NOW, ns)) == 0;
}
#else
typedef struct dm_sem_s *dm_sem;
dm_sem dm_sem_new(void);
void dm_sem_post(dm_sem s);
int dm_sem_wait(dm_sem s, int64_t ns);                       // ns < 0: for ever; 1 taken, 0 timed out
#endif
void dm_sem_free(dm_sem s);

// Another thread, stopped where it runs. A handle comes from dm_hthread_self on that thread, or from dm_hthreads_all (released after)
typedef uintptr_t dm_hthread_t;
typedef struct { uint64_t x[29], fp, lr, sp, pc; uint32_t cpsr, fpcr, fpsr; int has_v; uint8_t v[32][16]; } dm_regs;
dm_hthread_t dm_hthread_self(void);
int dm_hthread_suspend(dm_hthread_t h);
int dm_hthread_resume(dm_hthread_t h);
int dm_hthread_regs(dm_hthread_t h, dm_regs *r, int with_v);
int dm_hthreads_all(dm_hthread_t *out, int max);
void dm_hthreads_release(dm_hthread_t *h, int n);
