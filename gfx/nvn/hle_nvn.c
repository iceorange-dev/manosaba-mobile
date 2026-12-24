// NVN's takeover: the interface the game gets from nvnBootstrapLoader. Objects (device, pools, textures, samplers, windows, syncs) are real; state,
// bindings, draws and clears are recorded into the command memory the game gave and replayed at submit by the backend (nvn_backend.h: Metal, Vulkan).
// GPU address = CPU address; a sync object is a submission's fence value.
// Here are the functions the game's code can call: main reads 250 of the 534 function pointers it asks for. One without a row here (16 of them, indirect
// draws among others) gives a stub that reports its first call in red and returns 0 (host/hle/hle.c)
#include "../../host/hle.h"
#include "nvn_backend.h"
#include "core/state.h"
#include "../tex/nvn_deswizzle.h"
#include "nvn_hmap.h"
#include "nvn_pace.h"
#include "nvn_perfline.h"
#include "../../host/config.h"
#include "../../host/front.h"
#include "../../host/game.h"
#include "../../host/plat.h"
#include <mach/mach_time.h>
#include <TargetConditionals.h>
#include <unistd.h>
#include <sys/param.h>

#define NVN(name, ret, ...) HLE(#name, ret, h_##name, __VA_ARGS__)
HLE_FORCE("nvnBootstrapLoader", "the whole NVN graphics interface is the host's (Metal / Vulkan); the sdk NVN driver does not run",
          void *, h_nvnBootstrapLoader, const char *name) { return (void *)(uintptr_t)resolve_import(NULL, name, 0); }
static uint64_t nvn_new_serial(void) { static _Atomic uint64_t n; return ++n; }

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

#include "hle/objects.inc"
#include "hle/textures.inc"
#include "hle/commands.inc"
#include "hle/present.inc"
