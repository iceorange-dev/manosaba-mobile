// nn::hid: controllers. The console is docked and has one player with one full controller: Npad 0 is what the front end, a game controller and the script
// do; every other Npad and style is not connected. Vibration goes to the front end.
#include "hle_local.h"
#include "dm_input.h"
#include <math.h>

// ---------- What the player holds ----------
// A press is kept until the game's next read: one shorter than the time between two reads counts too
typedef struct { _Atomic uint64_t buttons, pressed, sticks; } pad_source;
static pad_source g_front, g_controller;
static void pad_set(pad_source *s, pad_state p) {
    uint64_t before = atomic_exchange(&s->buttons, p.buttons);
    atomic_fetch_or(&s->pressed, p.buttons & ~before);
    int16_t axes[4] = {(int16_t)p.lx, (int16_t)p.ly, (int16_t)p.rx, (int16_t)p.ry};
    uint64_t sticks;
    memcpy(&sticks, axes, sizeof sticks);
    atomic_store(&s->sticks, sticks);
}
static pad_state pad_get(pad_source *s) {
    uint64_t sticks = atomic_load(&s->sticks);
    int16_t axes[4];
    memcpy(axes, &sticks, sizeof axes);
    return (pad_state){atomic_load(&s->buttons) | atomic_exchange(&s->pressed, 0), axes[0], axes[1], axes[2], axes[3]};
}
void dm_input_set(uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry) { pad_set(&g_front, (pad_state){buttons, lx, ly, rx, ry}); }
void dm_pad_set(uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry) { pad_set(&g_controller, (pad_state){buttons, lx, ly, rx, ry}); }

// ---------- What the game reads ----------
typedef struct { int64_t sampling; uint64_t buttons; int32_t lx, ly, rx, ry; uint32_t attributes, _pad; } npad_state;   // of every style
_Static_assert(sizeof(npad_state) == 0x28, "NpadFullKeyState");
enum { STYLE_FULL_KEY = 1, CONNECTED = 1 };
static _Atomic int64_t g_sampling;

static void take_stick(int32_t to[2], int32_t x, int32_t y) {   // of the first source that pushes it, within the circle the console's sticks move in
    if (to[0] || to[1]) return;
    double length = hypot(x, y), k = length > DM_STICK_MAX ? DM_STICK_MAX / length : 1;
    to[0] = (int32_t)(x * k);
    to[1] = (int32_t)(y * k);
}
static npad_state player_state(void) {
    pad_state from[] = {dm_script_pad(), pad_get(&g_front), pad_get(&g_controller)};
    uint64_t buttons = 0;
    int32_t left[2] = {0}, right[2] = {0};
    for (size_t i = 0; i < sizeof from / sizeof *from; i++) {
        buttons |= from[i].buttons;
        take_stick(left, from[i].lx, from[i].ly);
        take_stick(right, from[i].rx, from[i].ry);
    }
    buttons |= dm_stick_dirs(left[0], left[1], right[0], right[1]);
    return (npad_state){.buttons = buttons, .lx = left[0], .ly = left[1], .rx = right[0], .ry = right[1], .attributes = CONNECTED};
}
static void full_key(npad_state *out, const uint32_t *npad) {
    *out = *npad == 0 ? player_state() : (npad_state){0};
    out->sampling = atomic_fetch_add(&g_sampling, 1) + 1;
}
static void not_connected(npad_state *out) { *out = (npad_state){.sampling = atomic_fetch_add(&g_sampling, 1) + 1}; }
static int full_keys(npad_state *out, int n, const uint32_t *npad) {   // the newest is all there is
    if (n > 0) full_key(out, npad);
    return n > 0;
}
static int none_connected(npad_state *out, int n) {
    if (n > 0) not_connected(out);
    return n > 0;
}
static uint32_t npad_style(const uint32_t *npad) { return *npad == 0 ? STYLE_FULL_KEY : 0; }
TAKEOVERS(k_npad) = {
    ANSWER("_ZN2nn3hid15GetNpadStyleSetERKj", npad_style), ANSWER("_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", full_key),
    ANSWER("_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", not_connected),
    ANSWER("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", not_connected),
    ANSWER("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj", not_connected),
    ANSWER("_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj", not_connected),
    ANSWER("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj", full_keys),
    ANSWER("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj", none_connected),
    ANSWER("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj", none_connected),
    ANSWER("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj", none_connected),
    ANSWER("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj", none_connected),
};
HLE_FORCE("_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE", "never set: the style never changes", void,
          npad_style_event, const uint32_t *npad, void *event, int clear) {
    (void)npad;
    hle_bind_system_event(event, clear == 1);
}
HLE_FORCE("_ZN2nn3hid21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE", "one player, with Npad 0", Result, npad_applet,
          uint32_t *result) {
    result[0] = 1;   // int8 playerCount
    result[1] = 0;   // selectedId
    return RES_OK;
}
HLE_FORCE("_ZN2nn3hid16GetKeyboardStateEPNS0_13KeyboardStateE", "no keyboard: only its sampling number moves", void, keyboard_state, int64_t out[6]) {
    static _Atomic int64_t sampling;
    memset(out, 0, 0x30);
    out[0] = atomic_fetch_add(&sampling, 1) + 1;
}

static _Atomic int g_hold = 1, g_mode;   // settings the game reads back (hold 1: horizontal, the console's default)
HLE_FORCE("_ZN2nn3hid18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", "kept", void, npad_set_hold, int hold) { atomic_store(&g_hold, hold); }
HLE_FORCE("_ZN2nn3hid18GetNpadJoyHoldTypeEv", "as set", int, npad_hold, void) { return atomic_load(&g_hold); }
HLE_FORCE("_ZN2nn3hid24SetNpadCommunicationModeENS0_21NpadCommunicationModeE", "kept", void, npad_set_mode, int mode) { atomic_store(&g_mode, mode); }
HLE_FORCE("_ZN2nn3hid24GetNpadCommunicationModeEv", "as set", int, npad_mode, void) { return atomic_load(&g_mode); }

// ---------- Vibration motors and motion sensors ----------
// A handle is the SDK's {device type, Npad, index}: type 3 full key, 4 handheld, 5 Joy-Con pair, 6 left, 7 right, in the order of the style bits
typedef struct { int count; uint32_t first; } devices;
static const devices k_motors[] = {{2, 0}, {2, 0}, {2, 0}, {1, 0}, {1, 1}}, k_sensors[] = {{1, 2}, {1, 2}, {2, 0}, {1, 0}, {1, 1}};
static int device_handles(const devices *by_style, uint32_t *out, int max, uint32_t npad, uint32_t style) {
    if (style > 0x1f || __builtin_popcount(style) != 1) return 0;
    uint32_t s = (uint32_t)__builtin_ctz(style);
    int n = by_style[s].count < max ? by_style[s].count : max;
    for (int i = 0; i < n; i++) out[i] = (3 + s) | (npad & 0xff) << 8 | (by_style[s].first + (uint32_t)i) << 16;
    return n;
}
HLE_FORCE("_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", "the SDK's handles", int,
          motor_handles, uint32_t *out, int max, const uint32_t *npad, uint32_t style) { return device_handles(k_motors, out, max, *npad, style); }
HLE_FORCE("_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", "the SDK's handles", int,
          sensor_handles, uint32_t *out, int max, const uint32_t *npad, uint32_t style) { return device_handles(k_sensors, out, max, *npad, style); }
HLE_FORCE("_ZN2nn3hid21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateERKNS0_19SixAxisSensorHandleE", "not connected", void, sensor_state, void *out) {
    memset(out, 0, 0x60);
}
HLE_FORCE("_ZN2nn3hid32GetSixAxisSensorFusionParametersEPfS1_RKNS0_19SixAxisSensorHandleE", "none", void, sensor_parameters, float *power, float *range) {
    *power = *range = 0;
}
void dm_motion_set(const float acceleration[3], const float turn[3], uint64_t t_ns) { (void)acceleration; (void)turn; (void)t_ns; }   // (front/procon_mac.m)
void dm_motion_lost(void) {}

typedef struct { float low, low_hz, high, high_hz; } vibration;   // nn::hid::VibrationValue: amplitudes 0-1
#define SILENT {0, 160, 0, 320}
static vibration g_now[2] = {SILENT, SILENT}, g_peak[2] = {SILENT, SILENT};   // left, right; the strongest since the front end's last look
static pthread_mutex_t g_vibration_lock = PTHREAD_MUTEX_INITIALIZER;
int dm_focus_now(void);   // hle_oe.c

static bool motor_connected(uint32_t handle) { return (handle & 0xffff) == 3; }   // the game sends to every style's
static int motor_side(uint32_t handle) { return handle >> 16 & 1; }
static float amplitude(float a) { return a > 0 ? fminf(a, 1) : 0; }                // (not a number: 0)
static vibration stronger(vibration a, vibration b) {
    if (b.low > a.low) { a.low = b.low; a.low_hz = b.low_hz; }
    if (b.high > a.high) { a.high = b.high; a.high_hz = b.high_hz; }
    return a;
}
HLE_FORCE("_ZN2nn3hid18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE", "to the front end", void, motor_send, const uint32_t *handle,
          const vibration *v) {
    if (!motor_connected(*handle)) return;
    vibration to = {amplitude(v->low), v->low_hz, amplitude(v->high), v->high_hz};
    int side = motor_side(*handle);
    HOLD(&g_vibration_lock);
    g_now[side] = to;
    g_peak[side] = stronger(g_peak[side], to);
}
HLE_FORCE("_ZN2nn3hid23GetActualVibrationValueEPNS0_14VibrationValueERKNS0_21VibrationDeviceHandleE", "as sent", void, motor_value, vibration *out,
          const uint32_t *handle) {
    HOLD(&g_vibration_lock);
    *out = motor_connected(*handle) ? g_now[motor_side(*handle)] : (vibration)SILENT;
}
HLE_FORCE("_ZN2nn3hid22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE", "a linear motor, left 1 or right 2", void,
          motor_info, uint32_t *out, const uint32_t *handle) {
    out[0] = 1;
    out[1] = (uint32_t)motor_side(*handle) + 1;
}
int dm_vibration_take(float out[2][4]) {   // silent, and what played forgotten, while the game is not in focus
    HOLD(&g_vibration_lock);
    bool any = false;
    for (int side = 0; side < 2; side++) {
        if (dm_focus_now() != 1) g_now[side] = g_peak[side] = (vibration)SILENT;
        vibration v = stronger(g_now[side], g_peak[side]);
        g_peak[side] = (vibration)SILENT;
        memcpy(out[side], &v, sizeof v);
        any |= v.low > 0 || v.high > 0;
    }
    return any;
}
