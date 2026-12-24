// Android's face buttons (android/input_map.h); by_position (DM_FACE_BUTTONS=position): the right one A, as on the Switch, whatever is printed on it.
#pragma once
#include <string.h>
#include "dm_input.h"
static inline int dm_face_by_position(const char *mode, const char *category, const char *vendor) {
    (void)category; (void)vendor; return mode && !strcmp(mode, "position");
}
static inline uint64_t dm_gamepad_face_by(int a, int b, int x, int y, int by_position) {
    if (by_position) return dm_gamepad_face_by(b, a, y, x, 0);
    return (a ? DM_BTN_A : 0) | (b ? DM_BTN_B : 0) | (x ? DM_BTN_X : 0) | (y ? DM_BTN_Y : 0);
}
