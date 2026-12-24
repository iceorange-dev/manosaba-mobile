// The commands of a file, a line written in two parts, a file put in its place.
#include <stdarg.h>
#include "../front/cmdchan.c"
#include "check.h"
static char g_did[512]; static _Atomic int g_quit;
static void did(const char *fmt, ...) {
    va_list a; va_start(a, fmt); size_t n = strlen(g_did); vsnprintf(g_did + n, sizeof g_did - n, fmt, a); va_end(a);
}
const dm_config *dm_cfg(void) {
    static dm_config c; static char path[600]; if (!*path) snprintf(path, sizeof path, "%s/t_cmdchan.txt", getenv("TMPDIR")); c.commands = path;
    return &c;
}
uint32_t hid_key_mask(const char *name) { return !strcmp(name, "A") ? 1 : !strcmp(name, "MINUS") ? 2048 : 0; }
void hid_cmd_keys(uint64_t down, uint64_t up) { did(down ? "+%llu " : "-%llu ", (unsigned long long)(down | up)); }
uint64_t dm_nvn_frame_count(void) { static uint64_t n; return ++n; }
void dm_gfx_shot_at(long k, const char *path) { did("shot%ld:%s ", k, path); }
void dm_host_shutdown(const char *why) { (void)why; g_quit++; }
static void append(const char *mode, const char *text) { FILE *f = fopen(dm_cfg()->commands, mode); fputs(text, f); fclose(f); }
static bool until(const char *want) {   // the channel has done just that; on a busy machine this takes a while
    for (int i = 0; i < 500 && strcmp(g_did, want); i++) usleep(10000);
    return !strcmp(g_did, want);
}
int main(void) {
    const char *path = dm_cfg()->commands; char other[640]; snprintf(other, sizeof other, "%s.new", path); unlink(path);
    dm_cmd_start();
    append("a", "# a comment\n\nkey A 1\nwait 5\nsleep 1\nshot /tmp/a b.png\nkey MIN");
    CHECK(until("+1 -1 shot1:/tmp/a b.png "), "%s", g_did);
    append("a", "US 1\nkey NOKEY\nthreads\n");
    CHECK(until("+1 -1 shot1:/tmp/a b.png +2048 -2048 "), "a line in two parts: %s", g_did);
    FILE *f = fopen(other, "w"); fputs("quit\n", f); fclose(f); rename(other, path);
    for (int i = 0; i < 500 && !g_quit; i++) usleep(10000);
    CHECK(g_quit == 1 && until("+1 -1 shot1:/tmp/a b.png +2048 -2048 "), "a file put in its place is followed from its start; no-commands did nothing: %s", g_did);
    return checked();
}
