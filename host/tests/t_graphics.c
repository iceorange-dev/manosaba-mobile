// link: host/config.c host/gen/manosaba/game_profile.c
// run: -- 0
// run: DM_RENDER_HEIGHT=720 -- 720
// run: DM_DISPLAY_SIZE=2852x1604 DM_RENDER_HEIGHT=1144 -- 1144
// The resolution hook (games/manosaba/graphics.c): what the game asks for, its display, and the iPhone Duo's window moving between its screens.
#include "../../games/manosaba/graphics.c"
#include "check.h"
module_t g_mod[MAX_MOD]; int g_nmod;
static int (*g_call[256])(uint64_t *); static void (*g_step)(const uint64_t *);
void dm_host_call_register(int num, int (*fn)(uint64_t *)) { g_call[num] = fn; }
void gate_obs_set(int id, void (*fn)(const uint64_t *)) { if (id == 1) g_step = fn; }
static int g_w, g_h, g_calls;
static void game_sets(int w, int h, int mode, uint64_t rate) { g_w = w; g_h = h; g_calls++; CHECK(mode == 1 && rate == 1ull << 32, "mode %d", mode); }
int main(int argc, char **argv) {
    const int lines = atoi(argv[argc - 1]); const bool duo = lines == 1144; uint32_t w, h;
    g_mod[0].base = (uint8_t *)main; dm_game_boot(); g_set_resolution = game_sets;
    g_call[0x81]((uint64_t[]){0, (uint64_t)&w, (uint64_t)&h});
    CHECK(duo ? w == 2852 && h == 1604 : w == 1920 && h == 1080, "the display is %ux%u", w, h);
    g_step(NULL); CHECK(!g_calls, "nothing to do without a new screen");
    if (duo) { dm_game_native_screen(1398, 2034); g_step(NULL); CHECK(!g_calls, "the screen it started on"); }
    g_call[0x80]((uint64_t[]){2560, 1440, 1});
    CHECK(g_w == (duo ? 2034 : lines ? 1280 : 2560) && g_h == (lines ? lines : 1440), "the game's own call: %dx%d", g_w, g_h);
    if (duo) {
        dm_game_native_screen(2853, 2007); g_step(NULL); g_step(NULL);
        CHECK(g_calls == 2 && g_w == 2852 && g_h == 1604, "opened: %dx%d, once", g_w, g_h);
    }
    return checked();
}
