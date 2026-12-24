// plat_linux.c's threads: one spins with known values in x19-x28 and v8-v15; it is stopped where it runs, its registers read, and stays stopped until resumed
// as often as suspended. dm_hthreads_all holds a thread's record past its end
#include "plat.h"
#include "check.h"
#include <string.h>
#include <unistd.h>

static volatile uint32_t g_stop; static volatile uint64_t g_count; static _Atomic dm_hthread_t g_h;
extern const char spin_begin[], spin_end[];
static void *spinner(void *unused) {
    g_h = dm_hthread_self();
    __asm__ volatile(
        "mov x19, #0x1900\n mov x20, #0x2000\n mov x21, #0x2100\n mov x22, #0x2200\n mov x23, #0x2300\n mov x24, #0x2400\n mov x25, #0x2500\n mov x26, #0x2600\n"
        "mov x27, #0x2700\n mov x28, #0x2800\n movi v8.16b, #0x88\n movi v9.16b, #0x99\n movi v10.16b, #0xa0\n movi v11.16b, #0xb1\n movi v12.16b, #0xc2\n"
        "movi v13.16b, #0xd3\n movi v14.16b, #0xe4\n movi v15.16b, #0xf5\n .globl spin_begin\n spin_begin:\n"
        "1: ldr x1, [%1]\n add x1, x1, #1\n str x1, [%1]\n ldr w0, [%0]\n cbz w0, 1b\n .globl spin_end\n spin_end:\n"
        :: "r"(&g_stop), "r"(&g_count)
        : "x0", "x1", "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15", "memory");
    return NULL;
}
static bool still(void) { uint64_t a = g_count; usleep(30000); return g_count == a; }
static bool listed(void) {
    dm_hthread_t all[64]; int n = dm_hthreads_all(all, 64); bool seen = false; for (int i = 0; i < n; i++) seen |= all[i] == g_h;
    dm_hthreads_release(all, n); return seen;
}
int main(void) {
    static const uint8_t v[8] = {0x88, 0x99, 0xa0, 0xb1, 0xc2, 0xd3, 0xe4, 0xf5};
    pthread_t th; pthread_create(&th, NULL, spinner, NULL); while (!g_h || !g_count) usleep(1000);
    CHECK(!still(), "it counts");
    CHECK(!dm_hthread_suspend(g_h) && still(), "suspended: it stops where it runs");
    dm_regs r; memset(&r, 0, sizeof r); bool ok = !dm_hthread_regs(g_h, &r, 1), x = ok, vectors = ok && r.has_v;
    for (unsigned i = 19; i <= 28; i++) x &= r.x[i] == (i / 10 << 12 | i % 10 << 8);
    for (int k = 0; k < 8; k++) for (int b = 0; b < 16; b++) vectors &= r.v[8 + k][b] == v[k];
    CHECK(x, "x19-x28 as it set them"); CHECK(vectors, "v8-v15 as it set them");
    CHECK(r.pc >= (uint64_t)(uintptr_t)spin_begin && r.pc <= (uint64_t)(uintptr_t)spin_end, "pc in its loop");
    CHECK(!dm_hthread_suspend(g_h) && !dm_hthread_resume(g_h) && still(), "suspended twice, resumed once: still stopped");
    CHECK(!dm_hthread_resume(g_h) && !still() && dm_hthread_resume(g_h), "resumed again: it runs, and cannot be resumed further");
    int64_t cpu = dm_hthread_cpu_us(g_h); usleep(50000); CHECK(cpu >= 0 && dm_hthread_cpu_us(g_h) - cpu > 20000, "its CPU time advances");
    CHECK(listed(), "it is listed");
    dm_hthread_t all[64]; int n = dm_hthreads_all(all, 64); g_stop = 1; pthread_join(th, NULL);
    CHECK(dm_hthread_suspend(g_h), "ended while its record is held: it cannot be suspended"); dm_hthreads_release(all, n);
    CHECK(!listed(), "ended: not listed");
    return done();
}
