// The setting "Native": the 16:9 picture a screen of w x h pixels holds, which the game takes as its display and renders at.
#pragma once
#include <string.h>
// Its height: the screen's short side or 9/16 of the long one, whichever is less; its width as the game's Screen.SetResolution works it out from
// 2560x1440; both even. 0 when under 360 lines
static inline int dm_native_size(unsigned w, unsigned h, unsigned *W, unsigned *H) {
    unsigned longer = w > h ? w : h, lines = w > h ? h : w;
    if (longer * 9 / 16 < lines) lines = longer * 9 / 16;
    lines &= ~1u; if (lines < 360) return 0;
    *H = lines; *W = ((2560u * lines + 720u) / 1440u) & ~1u;
    return 1;
}
// The same, at most the display the game made its window textures for (dw x dh)
static inline int dm_native_fit(unsigned w, unsigned h, unsigned dw, unsigned dh, unsigned *W, unsigned *H) {
    if (!dm_native_size(w, h, W, H)) return 0;
    return (*H <= dh && *W <= dw) || dm_native_size(dw, dh, W, H);
}
// The iPhone Duo's inner display: closed, the system lists only the outer one, and the window textures must hold both
static inline int dm_native_other_screen(const char *machine, unsigned *w, unsigned *h) {
    if (strcmp(machine, "iPhone19,4")) return 0;
    *w = 2007; *h = 2853; return 1;
}
