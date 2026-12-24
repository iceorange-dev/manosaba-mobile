// NVN functions are rows of the host's import table (host/hle.h HLE): the game asks nvnBootstrapLoader for them by name and gets what an import of that
// name would: the implementation on the thread's host stack, or a stub that reports its first call in red and returns 0 (host/hle/hle.c).
#define NVN(name, ret, ...) HLE(#name, ret, h_##name, __VA_ARGS__)
uint64_t nvn_new_serial(void) { static _Atomic uint64_t n; return ++n; }
HLE_FORCE("nvnBootstrapLoader", "the whole NVN graphics interface is the host's (Metal / Vulkan); the sdk NVN driver does not run",
          void *, h_nvnBootstrapLoader, const char *name) { return (void *)(uintptr_t)resolve_import(NULL, name, 0); }

// Boolean parameters: Switch callers do not extend them, only the low 8 bits count
#define B(x) ((x) & 0xff)

#include "../nvn_obj.h"
#include "../nvn_hmap.h"

// ---------- One thread at a time in the backend, none while the app is in the background ----------
static pthread_mutex_t g_gfx_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_gfx_cv = PTHREAD_COND_INITIALIZER;
static bool g_suspended;
static void gfx_enter(void) { pthread_mutex_lock(&g_gfx_mu); while (g_suspended) pthread_cond_wait(&g_gfx_cv, &g_gfx_mu); }
static void gfx_leave(void) { pthread_mutex_unlock(&g_gfx_mu); }
void dm_gfx_suspend(int on) {
    pthread_mutex_lock(&g_gfx_mu);   // (held: no call is inside the backend)
    g_suspended = on;
    if (on) mtl_drain();             // iOS allows no GPU work in the background
    pthread_cond_broadcast(&g_gfx_cv);
    pthread_mutex_unlock(&g_gfx_mu);
    LOG("[nvn] graphics %s", on ? "suspended: GPU work drained" : "resumed");
}
