// The clocks, the end of the program, and the SDK's random numbers.
#include "hle_local.h"
#include "front.h"
#include "plat.h"
#include <TargetConditionals.h>
#include <mach/mach_time.h>
#include <signal.h>
#include <unistd.h>

uint64_t now_ns(void) {
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return mach_absolute_time() * tb.numer / tb.denom;
}

// ---------- Guest clock: every system counter the game reads ----------
// It stands still while the app is in the background or the keyboard is up, and goes on from there: the game sees no jump
static _Atomic uint64_t g_frozen_at, g_lag;   // its time while frozen (0: it runs); how far it is behind the host's
static unsigned g_freeze_reasons;
static pthread_mutex_t g_freeze_lock = PTHREAD_MUTEX_INITIALIZER;

uint64_t guest_ns(void) { uint64_t frozen = atomic_load(&g_frozen_at); return frozen ? frozen : now_ns() - atomic_load(&g_lag); }

void guest_clock_freeze_for(int reason, int on) {
    HOLD(&g_freeze_lock);
    unsigned before = g_freeze_reasons, bit = 1u << reason;
    g_freeze_reasons = on ? before | bit : before & ~bit;
    if (!before && g_freeze_reasons) atomic_store(&g_frozen_at, now_ns() - atomic_load(&g_lag));
    if (before && !g_freeze_reasons) {
        atomic_store(&g_lag, now_ns() - atomic_load(&g_frozen_at));
        atomic_store(&g_frozen_at, 0);
    }
}

int guest_clock_frozen_for(int reason) { HOLD(&g_freeze_lock); return g_freeze_reasons >> reason & 1; }

void dm_guest_frame_tick(void) { crash_watch_frame(); }   // every present: the watchdog sees the game alive

// ---------- Random numbers: the console's come from a service ----------
static void random_bytes(void *p, size_t n) { arc4random_buf(p, n); }
TAKEOVERS(k_random) = {
    ANSWER("_ZN2nn6crypto36GenerateCryptographicallyRandomBytesEPvm", random_bytes),
    ANSWER("_ZN2nn2os19GenerateRandomBytesEPvm", random_bytes),
};
HLE_FORCE("getentropy", "random bytes, at most 256 at once", int, os_getentropy, void *p, size_t n) {
    if (n > 256) return -1;
    random_bytes(p, n);
    return 0;
}

// ---------- The end of the program: SIGTERM, the quit command, the app terminated ----------
int dm_fs_save_pending(void);   // hle_fs.c: the game wrote to its save and has not committed yet
int dm_oe_exit_section(void);   // hle_oe.c: the game is inside a section an exit must not cut
// What a front end may do more, by a function of its own: note an orderly exit (iOS), tell the player that a save was not written
__attribute__((weak)) void dm_exit_note(void) {}
__attribute__((weak)) void front_save_failed(int error) { (void)error; }

enum { QUIT_WAIT_S = TARGET_OS_OSX ? 15 : 3 };     // iOS ends a terminating app soon after

static bool busy_saving(void) { return dm_fs_save_pending() || dm_oe_exit_section(); }
static void exit_late(void) {
    LOG("[red] exit did not finish within 1.5 s, exiting now");
    _exit(0);
}

void dm_host_shutdown(const char *why) {
    static atomic_flag once = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&once)) return;
    dm_exit_note();
    LOG("%s received: exiting", why);
    for (uint64_t end = now_ns() + QUIT_WAIT_S * 1000000000ull; busy_saving() && now_ns() < end;) usleep(10000);
    if (busy_saving()) LOG("[red] exiting while the game is saving");
    dm_after_ms(1500, exit_late);
    dm_audio_suspend(1);
    dm_gfx_suspend(1);
    _exit(0);
}
static void on_term(void) { dm_host_shutdown("SIGTERM"); }
void dm_term_install(void) { dm_on_signal(SIGTERM, on_term); }
