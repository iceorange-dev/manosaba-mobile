// settings.c: the panel's file under env.txt, in the environment at the start and as read again during play; the render height "native"
#include "settings.h"
#include "check.h"
#include <stdlib.h>
#include <string.h>

static void put(const char *path, const char *text) { FILE *f = fopen(path, "w"); fputs(text, f); fclose(f); }
static bool is(const char *name, const char *want) { const char *v = getenv(name); return want ? v && !strcmp(v, want) : !v; }
static void boot(const char *settings, const char *env, unsigned w, unsigned h) {
    unsetenv("DM_FPS"); unsetenv("DM_HOT_HOLD"); unsetenv("DM_RENDER_HEIGHT"); unsetenv("DM_DISPLAY_SIZE");
    put("t_settings.txt", settings); put("t_env.txt", env); settings_boot("t_settings.txt", "t_env.txt", w, h);
}
int main(void) {
    boot("DM_FPS=30\nDM_HOT_HOLD=0\n", "DM_HOT_HOLD=1\n", 0, 0);
    CHECK(is("DM_FPS", "30") && is("DM_HOT_HOLD", "1"), "both files are taken, env.txt's value winning");
    player_settings p = settings_now(); CHECK(p.fps == 30 && p.cool_when_hot && !p.perf_line, "the same during play");
    put("t_settings.txt", "DM_PERF_LINE=1\n"); p = settings_now();
    CHECK(p.fps == 60 && p.perf_line && is("DM_FPS", "30"), "a change of the file shows during play and leaves the environment alone");
    boot("DM_RENDER_HEIGHT=native\n", "", 2608, 1200);
    CHECK(is("DM_RENDER_HEIGHT", "1200") && is("DM_DISPLAY_SIZE", "2132x1200"), "native on a 2608x1200 screen");
    boot("DM_RENDER_HEIGHT=native\n", "", 0, 0);
    CHECK(is("DM_RENDER_HEIGHT", NULL) && is("DM_DISPLAY_SIZE", NULL), "native on an unknown screen: the game's own");
    remove("t_settings.txt"); remove("t_env.txt"); return done();
}
