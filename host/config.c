#include "config.h"
#include "game.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <TargetConditionals.h>

static dm_config g_cfg;

static const char *text(const char *name, const char *otherwise) { const char *e = getenv(name); return e && *e ? e : otherwise; }
static bool flag(const char *name, bool otherwise) { return strcmp(text(name, otherwise ? "1" : "0"), "0") != 0; }
static unsigned number(const char *name, unsigned lo, unsigned hi) {
    unsigned long v = strtoul(text(name, "0"), NULL, 10); return v >= lo && v <= hi ? (unsigned)v : 0;
}

static const char *under_root(const char *relative) {
    char home[1024], path[2048];
    snprintf(home, sizeof home, "%s/dm-work", text("HOME", "."));
    snprintf(path, sizeof path, "%s/%s", text("DM_ROOT", home), relative);
    return strdup(path);
}

static dm_sound sound(void) {
    if (!flag("DM_AUDIO", TARGET_OS_IPHONE)) return DM_SOUND_SILENT;
    return flag("DM_AUDIO_MUTE", false) ? DM_SOUND_MUTED : DM_SOUND_ON;
}

static void load(void) {
    g_cfg = (dm_config){
        .product = text("DM_PRODUCT", under_root(dm_game.ws.product)),
        .romfs = text("DM_ROMFS", under_root(dm_game.ws.romfs)), .sysfont = text("DM_SYSFONT", under_root(dm_game.ws.sysfont)),
        .shader_map = text("DM_NVN_SHMAP", under_root(dm_game.ws.shader_map)),
        .shaders = text("DM_VK_SHADERS", text("DM_MSL_DIR", under_root(dm_game.ws.msl))),
        .save = text("DM_SAVE", under_root("run/save")), .temp = text("DM_TEMP", under_root("run/temp")),
            .cache = text("DM_CACHE", under_root("run/cache")),
        .pipeline_cache = text("DM_VK_PCACHE", NULL), .language = text("DM_LANG", dm_game.language),
        .sound = sound(), .fps = number("DM_FPS", 30, 30) ? DM_FPS_30 : DM_FPS_60, .render_lines = number("DM_RENDER_HEIGHT", 360, 8192),
        .display_w = (unsigned)dm_game.screen_w, .display_h = (unsigned)dm_game.screen_h,
        .upscale = flag("DM_UPSCALE", false), .perf_line = flag("DM_PERF_LINE", false), .window = flag("DM_WINDOW", false),
        .keys = text("DM_KEYS", NULL), .commands = text("DM_CMD", NULL), .shots = text("DM_NVN_SHOT", NULL), .watch_s = number("DM_WATCH", 1, 86400),
    };
    unsigned w, h;
    if (sscanf(text("DM_DISPLAY_SIZE", ""), "%ux%u", &w, &h) == 2 && w >= 640 && w <= 8192 && h >= 360 && h <= 8192) {
        g_cfg.display_w = w & ~1u; g_cfg.display_h = h & ~1u;
    }
}

const dm_config *dm_cfg(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, load); return &g_cfg; }

void dm_config_publish(void) {
    const dm_config *c = dm_cfg();
    setenv("DM_ROMFS", c->romfs, 0); setenv("DM_SYSFONT", c->sysfont, 0); setenv("DM_NVN_SHMAP", c->shader_map, 0);
    setenv("DM_MSL_DIR", c->shaders, 0);
}
