// The render resolution. The game keeps its PC version's display settings but offers no menu for them on the Switch: at startup it asks for 2560x1440,
// of which its window textures hold 1920x1080. rules.py turns its two "how big is the display" functions and Screen.SetResolution into host calls,
// so the game renders its own picture, interface included, at the size chosen in the settings.
#include <stdatomic.h>
#include "config.h"
#include "dm.h"
#include "game.h"
#include "hle.h"
#include "native_size.h"

typedef struct { unsigned w, h; } size;
static void (*g_set_resolution)(int width, int height, int mode, uint64_t refresh_rate);   // the four-argument overload
static size g_asked = {2560, 1440}; static int g_mode = 1;   // what the game asked for last (main thread)
static unsigned g_lines;                                     // rendered now; 0: as the game asks
static bool g_ready;                                         // the game has set its resolution once
static _Atomic uint64_t g_screen;                            // the screen the window moved to, height << 32 | width; 0: none new

static size at_lines(size s, unsigned lines) {   // keeping the shape
    return (size){(unsigned)(((uint64_t)s.w * lines + s.h / 2) / s.h) & ~1u, lines};
}
static size rendered(void) {   // what the game asked for at g_lines, within the display
    const dm_config *c = dm_cfg(); unsigned lines = g_lines < c->display_h ? g_lines : c->display_h;
    if (!lines || lines == g_asked.h) return g_asked;
    size s = at_lines(g_asked, lines);
    return s.w <= c->display_w ? s : at_lines(g_asked, (unsigned)((uint64_t)c->display_w * g_asked.h / g_asked.w) & ~1u);
}
static void apply(void) {
    size s = rendered(); LOG("graphics: the game asks for %ux%u, rendering at %ux%u", g_asked.w, g_asked.h, s.w, s.h);
    g_set_resolution((int)s.w, (int)s.h, g_mode, 1ull << 32);   // (a refresh rate of 0/1, as the original passes)
}

static int display_size(uint64_t *r) {   // (this, uint32_t *width, uint32_t *height)
    *(uint32_t *)r[1] = dm_cfg()->display_w; *(uint32_t *)r[2] = dm_cfg()->display_h;
    return 1;
}
static int set_resolution(uint64_t *r) {   // Screen.SetResolution(int width, int height, bool fullscreen)
    g_asked = (size){(uint32_t)r[0], (uint32_t)r[1]}; g_mode = r[2] & 1 ? 1 : 3;   // FullScreenWindow, Windowed
    apply(); g_ready = true;
    return 1;
}
// The iPhone Duo's window moves between its displays: the main loop's step, where SetResolution may be called, takes the new screen's lines
void dm_game_native_screen(unsigned w, unsigned h) { atomic_store(&g_screen, (uint64_t)h << 32 | w); }
static void main_loop_step(const uint64_t *regs) {
    (void)regs; const dm_config *c = dm_cfg(); unsigned w, h;
    uint64_t s = atomic_exchange(&g_screen, 0);
    if (!s || !dm_native_fit((uint32_t)s, (uint32_t)(s >> 32), c->display_w, c->display_h, &w, &h) || h == g_lines) return;
    g_lines = h;
    if (g_ready) apply();
}

void dm_game_boot(void) {
    g_set_resolution = (void (*)(int, int, int, uint64_t))(g_mod[0].base + 0x328c360);
    g_lines = dm_cfg()->render_lines;
    dm_host_call_register(0x80, set_resolution); dm_host_call_register(0x81, display_size);
    gate_obs_set(1, main_loop_step);
}
