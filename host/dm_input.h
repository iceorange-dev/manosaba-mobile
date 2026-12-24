// The front end's input as nn::hid takes it (hle_hid.c, hle_motion.c).
#pragma once
#include <stdint.h>
enum {   // nn::hid::NpadButton
    DM_BTN_A = 1u << 0, DM_BTN_B = 1u << 1, DM_BTN_X = 1u << 2, DM_BTN_Y = 1u << 3,
    DM_BTN_LS = 1u << 4, DM_BTN_RS = 1u << 5, DM_BTN_L = 1u << 6, DM_BTN_R = 1u << 7,
    DM_BTN_ZL = 1u << 8, DM_BTN_ZR = 1u << 9, DM_BTN_PLUS = 1u << 10, DM_BTN_MINUS = 1u << 11,
    DM_BTN_LEFT = 1u << 12, DM_BTN_UP = 1u << 13, DM_BTN_RIGHT = 1u << 14, DM_BTN_DOWN = 1u << 15,
    DM_BTN_STICK_L_LEFT = 1u << 16, DM_BTN_STICK_L_UP = 1u << 17, DM_BTN_STICK_L_RIGHT = 1u << 18, DM_BTN_STICK_L_DOWN = 1u << 19,
    DM_BTN_STICK_R_LEFT = 1u << 20, DM_BTN_STICK_R_UP = 1u << 21, DM_BTN_STICK_R_RIGHT = 1u << 22, DM_BTN_STICK_R_DOWN = 1u << 23,
};
#define DM_STICK_MAX 32767   // up is positive
// The sticks as the direction buttons the console adds: an axis at half its range or more
static inline uint64_t dm_stick_dirs(int32_t lx, int32_t ly, int32_t rx, int32_t ry) {
    const int32_t h = (DM_STICK_MAX + 1) / 2;
    return (lx <= -h ? DM_BTN_STICK_L_LEFT : 0) | (ly >= h ? DM_BTN_STICK_L_UP : 0) | (lx >= h ? DM_BTN_STICK_L_RIGHT : 0)
        | (ly <= -h ? DM_BTN_STICK_L_DOWN : 0) |
           (rx <= -h ? DM_BTN_STICK_R_LEFT : 0) | (ry >= h ? DM_BTN_STICK_R_UP : 0) | (rx >= h ? DM_BTN_STICK_R_RIGHT : 0)
               | (ry <= -h ? DM_BTN_STICK_R_DOWN : 0);
}
void dm_input_set(uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry);   // the keyboard
// controllers: buttons add up, a stick counts when the keyboard's rests
void dm_pad_set(uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry);
uint64_t dm_input_samples(void);
// gamepad.m (Apple), main thread
void dm_gamepad_start(void);
void dm_gamepad_release_all(void);   // out of focus: a button let go of there never reports it
// Motion in nn::hid's frame: acceleration in G, angular velocity in revolutions a second, t_ns on now_ns's clock; lost: the source went away
void dm_motion_set(const float acc[3], const float gyro[3], uint64_t t_ns);
void dm_motion_lost(void);
// The game's vibration, left and right {amplitude low, frequency low, amplitude high, frequency high}: the strongest since the last take, so a pulse
// shorter than the caller's interval is felt once. Returns whether any amplitude is above 0
int dm_vibration_take(float out[2][4]);
void dm_vibration_active(int on);
