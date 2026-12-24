#include "settings.h"
#include "envfile.h"
#include "native_size.h"

static char g_files[2][512];   // read in this order: the later one wins

static void take_env(const char *name, const char *value, void *unused) { setenv(name, value, 1); }
static void take_player(const char *name, const char *value, void *ctx) {
    player_settings *p = ctx; bool on = strcmp(value, "0") != 0;
    if (!strcmp(name, "DM_FPS")) p->fps = !strcmp(value, "30") ? 30 : 60;
    else if (!strcmp(name, "DM_HOT_HOLD")) p->cool_when_hot = on;
    else if (!strcmp(name, "DM_PERF_LINE")) p->perf_line = on;
}
void settings_boot(const char *settings, const char *env, unsigned w, unsigned h) {
    snprintf(g_files[0], sizeof g_files[0], "%s", settings); snprintf(g_files[1], sizeof g_files[1], "%s", env);
    for (int i = 0; i < 2; i++) dm_env_file_each(g_files[i], take_env, NULL);
    const char *lines = getenv("DM_RENDER_HEIGHT"); unsigned W, H; char b[32];
    if (!lines || strcmp(lines, "native")) return;
    if (!dm_native_size(w, h, &W, &H)) { unsetenv("DM_RENDER_HEIGHT"); return; }
    snprintf(b, sizeof b, "%ux%u", W, H); setenv("DM_DISPLAY_SIZE", b, 0);
    snprintf(b, sizeof b, "%u", H); setenv("DM_RENDER_HEIGHT", b, 1);
}
player_settings settings_now(void) {
    player_settings p = {60, true, false};
    for (int i = 0; i < 2; i++) dm_env_file_each(g_files[i], take_player, &p);
    return p;
}
