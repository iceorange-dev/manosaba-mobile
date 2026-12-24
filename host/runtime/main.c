// Starts the game: loads its modules, brings the SDK up in the order of its own nn::init::Start, enters nnMain.
#include <TargetConditionals.h>
#include "config.h"
#include "dm.h"
#include "front.h"
#include "game.h"

uint64_t g_t0_ns;

static void *need(const char *name) { void *p = guest_sym(name); if (!p) die("the game's modules do not define %s", name); return p; }
static void call(const char *name) { ((void (*)(void))need(name))(); }
static void guest_main(void) {
    guest_thread_init();
    uint32_t handle = svc_thread_main_init();
    call("_init_libc0");
    ((void (*)(uint64_t, uint64_t))need("nnosInitialize"))(handle, 0);
    call("_init_libc1");   // makes stdio's locks recursive: putc deadlocks without
    call("nninitInitializeSdkModule"); call("nninitStartup"); call("_init_libc2");
    run_module_inits();
    static char *argv[2]; argv[0] = (char *)dm_game.id;
    ((void (*)(int))need("_ZN2nn2os11SetHostArgcEi"))(1); ((void (*)(char **))need("_ZN2nn2os11SetHostArgvEPPc"))(argv);
    dm_game_boot();
    call("nnMain");
    LOG("nnMain returned");
}

static void load(void) {
    const dm_config *c = dm_cfg(); g_t0_ns = now_ns();
    LOG("game %s %s, product %s", dm_game.id, dm_game.version, c->product);
    crash_install(); crash_set_dump_hook(svc_thread_dump); dm_term_install();
    if (c->watch_s) crash_watch_start(c->watch_s);
    dm_config_publish();
    load_modules(c->product, dm_game.modules);
    hid_keys_init(); dm_cmd_start();
}
void dm_host_load(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, load); }

#if TARGET_OS_OSX
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
// Two games at once ran this Mac's GPU out of memory, and its driver panicked the kernel: one at a time, for the life of the process
static void wait_for_other_games(void) {
    char path[1024]; int n = snprintf(path, sizeof path, "%s/Library/Caches/dm-game-slot", getenv("HOME")); mkdir(path, 0755);
    snprintf(path + n, sizeof path - (size_t)n, "/lock");
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (flock(fd, LOCK_EX | LOCK_NB)) { LOG("waiting for the other game on this Mac to end"); flock(fd, LOCK_EX); }
}
#endif

int main(int argc, char **argv) {   // dmhost [product folder]
    if (argc > 1) setenv("DM_PRODUCT", argv[1], 1);
#if TARGET_OS_OSX
    wait_for_other_games();
#endif
    dm_host_load();
    crash_thread_init();   // (an early load was on another thread)
    front_run(guest_main);
    return 0;
}
