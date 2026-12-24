// link: host/runtime/crash.c host/runtime/plat_apple.c
// Each case runs in a child, whose exit code and standard error are judged.
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../dm.h"
#include "check.h"
static uint8_t g_fake[64]; static module_t g_module = {.name = "main", .base = g_fake, .size = sizeof g_fake};
module_t *module_of(const void *p) { return (uint8_t *)p >= g_fake && (uint8_t *)p < g_fake + sizeof g_fake ? &g_module : NULL; }
int guest_clock_frozen_for(int reason) { (void)reason; return 0; }

static char g_err[65536]; static double g_took;
static int child(void (*fn)(void)) {
    int p[2], status; pipe(p); time_t t0 = time(NULL);
    pid_t pid = fork(); if (!pid) { dup2(p[1], 2); close(p[0]); close(p[1]); fn(); _exit(0); }
    close(p[1]); size_t n = 0; ssize_t k; while ((k = read(p[0], g_err + n, sizeof g_err - 1 - n)) > 0) n += (size_t)k;
    g_err[n] = 0; close(p[0]); waitpid(pid, &status, 0); g_took = difftime(time(NULL), t0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
static void dump(void) { fprintf(stderr, "the threads\n"); }
__attribute__((noinline)) static void crash(void) { *(volatile int *)16 = 1; }
static void plain(void) { crash_install(); crash_set_dump_hook(dump); crash(); }
static void lock_held(void) {
    crash_install(); flockfile(stderr); pthread_t t; pthread_create(&t, NULL, (void *(*)(void *))(void *)crash, NULL); pause();
}
static void bad_frame(void) { crash_install(); __asm__ volatile("mov x29, #0x1000\n mov x0, #8\n ldr x0, [x0]" ::: "x0"); }
static int recurse(int n) { volatile char b[4096]; b[0] = (char)n; return recurse(n + 1) + b[0]; }
static void *overflow(void *u) { (void)u; crash_thread_init(); return (void *)(intptr_t)recurse(0); }
static void small_stack(void) { crash_install(); pthread_t t; pthread_create(&t, NULL, overflow, NULL); pthread_join(t, NULL); }
static int handled(void *addr, int is_write, void *uc) { _exit(addr == (void *)16 && is_write && uc ? 7 : 8); }
static void hooked(void) { crash_install(); dm_fault_hook_register(handled); crash(); }
static void timed(void) { crash_watch_start(1); for (;;) { crash_watch_frame(); usleep(10000); } }

int main(void) {
    CHECK(child(plain) == 128 + SIGSEGV && strstr(g_err, "CRASH signal 11 address 0x10 pc ") && strstr(g_err, "x28=")
        && strstr(g_err, "backtrace: 0x"), "the report: %s", g_err);
    CHECK(strstr(g_err, "in crash+") && strstr(g_err, "the threads\n"), "its second part: names and threads: %s", g_err);
    CHECK(child(lock_held) == 128 + SIGSEGV && strstr(g_err, "CRASH signal 11") && g_took <= 5,
        "stderr's lock held elsewhere: the first part, and an end after 3 s (%.0f s)", g_took);
    CHECK(child(bad_frame) == 128 + SIGSEGV && strstr(g_err, "CRASH signal 11"), "a corrupt frame pointer: %s", g_err);
    CHECK(child(small_stack) == 128 + SIGSEGV || strstr(g_err, "CRASH signal 10"), "a stack overflow, on the thread's signal stack: %s", g_err);
    CHECK(child(hooked) == 7, "a fault hook comes first, told of the write");
    CHECK(child(timed) == 128 + SIGALRM && strstr(g_err, "time is up"), "the watch ends a run at its time: %s", g_err);
    return checked();
}
