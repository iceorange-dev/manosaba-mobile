// Android's input in the game's terms: keys and axes to the Switch's buttons and sticks, a place in the window to one in the picture (tests/t_input.c)
#pragma once
#include <android/keycodes.h>
#include <math.h>
#include <stdbool.h>
#include "dm_input.h"

// A controller key's Switch button, by the letters the system names; 0: not the game's (volume, Home)
static inline uint64_t input_key(int32_t key) {
    static const struct { int32_t key; uint32_t button; } map[] = {
        {AKEYCODE_BUTTON_A, DM_BTN_A}, {AKEYCODE_BUTTON_B, DM_BTN_B}, {AKEYCODE_BUTTON_X, DM_BTN_X}, {AKEYCODE_BUTTON_Y, DM_BTN_Y},
        {AKEYCODE_BUTTON_L1, DM_BTN_L}, {AKEYCODE_BUTTON_R1, DM_BTN_R}, {AKEYCODE_BUTTON_L2, DM_BTN_ZL}, {AKEYCODE_BUTTON_R2, DM_BTN_ZR},
        {AKEYCODE_BUTTON_THUMBL, DM_BTN_LS}, {AKEYCODE_BUTTON_THUMBR, DM_BTN_RS}, {AKEYCODE_BUTTON_START, DM_BTN_PLUS}, {AKEYCODE_BUTTON_SELECT, DM_BTN_MINUS},
        {AKEYCODE_DPAD_UP, DM_BTN_UP}, {AKEYCODE_DPAD_DOWN, DM_BTN_DOWN}, {AKEYCODE_DPAD_LEFT, DM_BTN_LEFT}, {AKEYCODE_DPAD_RIGHT, DM_BTN_RIGHT}};
    for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].key == key) return map[i].button;
    return 0;
}
static inline int32_t input_stick(float v) { return (int32_t)lroundf(fmaxf(-1, fminf(1, v)) * DM_STICK_MAX); }
// The hat and the triggers, which many controllers report as axes
static inline uint64_t input_axes(float hat_x, float hat_y, float left, float right) {
    return (hat_x < -.5f ? DM_BTN_LEFT : 0) | (hat_x > .5f ? DM_BTN_RIGHT : 0) | (hat_y < -.5f ? DM_BTN_UP : 0) | (hat_y > .5f ? DM_BTN_DOWN : 0) |
           (left > .5f ? DM_BTN_ZL : 0) | (right > .5f ? DM_BTN_ZR : 0);
}

typedef struct { float x, y, w, h; } input_rect;
static inline input_rect input_picture(float w, float h, float shape) {   // the picture in a w x h window (vk_present.c fit); shape: its width / its height
    input_rect r = {0, 0, w, h};
    if (w / h > shape * 1.01f) r.w = floorf(h * shape); else if (shape > w / h * 1.01f) r.h = floorf(w / shape);
    r.x = floorf((w - r.w) / 2); r.y = floorf((h - r.h) / 2); return r;
}
static inline bool input_touch(input_rect r, float *x, float *y) {   // a finger's place becomes [0, 1) of the picture; false: it was outside, now at the edge
    float u = (*x - r.x) / r.w, v = (*y - r.y) / r.h; *x = fmaxf(0, fminf(.99999f, u)); *y = fmaxf(0, fminf(.99999f, v));
    return u >= 0 && u < 1 && v >= 0 && v < 1;
}
