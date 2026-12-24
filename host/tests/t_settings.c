// link: host/config.c host/gen/manosaba/game_profile.c
// What the host is told: the settings file, the settings themselves, the device's language; and the time before each line of its log.
#include <stdint.h>
#include "../config.h"
#include "../envfile.h"
#include "../lang.h"
#include "../logstamp.h"
#include "check.h"
static void set(const char *name, const char *value, void *n) { ++*(int *)n; setenv(name, value, 1); }
static bool is(const char *a, const char *b) { return a && b ? !strcmp(a, b) : a == b; }
int main(void) {
    char path[600], line[200] = ""; int n = 0; snprintf(path, sizeof path, "%s/t_settings.txt", getenv("TMPDIR"));
    FILE *f = fopen(path, "w");
    fputs("# DM_SAVE=/no\n\n  DM_SAVE = /a folder/save \r\nDM_FPS=30\nDM_FPS=31\nHOME=/no\nDM_AUDIO=1\nDM_BAD-NAME=1\n"
          "DM_KEYS=\nMTL_HUD_ENABLED=1\nDM_DISPLAY_SIZE=2241x1261\nDM_RENDER_HEIGHT=99\nDM_ROOT=/w", f);
    fclose(f);
    CHECK(dm_env_file_each(path, set, &n) == 9 && n == 9 && dm_env_file_each("/nowhere", set, &n) == -1, "%d settings taken", n);
    const dm_config *c = dm_cfg();
    CHECK(is(c->save, "/a folder/save") && strcmp(getenv("HOME"), "/no") && !c->keys, "save %s", c->save);
    CHECK(c->fps == DM_FPS_60 && c->sound == DM_SOUND_ON && !c->upscale && !c->watch_s && c->render_lines == 0,
        "a frame rate and a height out of range are the game's own");
    CHECK(c->display_w == 2240 && c->display_h == 1260 && is(c->language, "zh-Hans"), "display %ux%u, language %s", c->display_w, c->display_h,
        c->language);
    CHECK(!strncmp(c->romfs, "/w/", 3) && !strncmp(c->product, "/w/", 3), "the workspace's: %s", c->romfs);

    static const char *const tags[][2] = {{"zh-Hant-TW", "zh-Hant"}, {"zh-HK", "zh-Hant"}, {"zh_TW", "zh-Hant"}, {"yue", "zh-Hant"}, {"zh-Hans-HK", "zh-Hans"}, {"zh", "zh-Hans"}, {"zh-SG", "zh-Hans"},
                                          {"cmn-Hans-CN", "zh-Hans"}, {"ja-JP", NULL}, {"en-HK", NULL}, {"", NULL}, {NULL, NULL}};
    for (size_t i = 0; i < sizeof tags / sizeof *tags; i++) CHECK(is(dm_lang_pick(tags[i][0], ""), tags[i][1]), "%s", tags[i][0]);

    f = fopen(path, "w+"); FILE *s = logstamp_stream(fileno(f)); fprintf(s, "[dm] one"); fputc('\n', s); fprintf(s, "two\nthree\n"); fflush(s);
    rewind(f); int stamped = 0, ms;
    while (fgets(line, sizeof line, f)) stamped += sscanf(line, "[%*4d-%*2d-%*2dT%*2d:%*2d:%*2d.%3dZ] ", &ms) == 1 && line[26] == ' ';
    CHECK(stamped == 3 && !strcmp(line + 27, "three\n"), "%d lines stamped, the last: %s", stamped, line);
    return checked();
}
