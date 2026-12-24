// link: host/hle/hle_keys.c host/hle/hle_touch.c
// Controllers, the script, touches and vibration (hle/hle_hid.c, hle_keys.c, hle_touch.c), as the game reads them.
#include "../hle/hle_hid.c"
#include "../front.h"
#include "../game.h"

const dm_game_profile dm_game = {.screen_w = 1920, .screen_h = 1080};
static dm_config g_config = {.keys = "A@10+5,LSL@10,T0.5:0.25@20,B@f100,X@f200+10"};
const dm_config *dm_cfg(void) { return &g_config; }
static uint64_t g_seconds, g_frame;
static int g_focus = 1;
uint64_t now_ns(void) { return g_seconds * 1000000000; }
uint64_t guest_ns(void) { return now_ns(); }
uint64_t dm_nvn_frame_count(void) { return g_frame; }
int dm_focus_now(void) { return g_focus; }
void hle_bind_system_event(void *event, int autoclear) { (void)event; (void)autoclear; }
uint32_t hid_key_mask(const char *name);
void hid_cmd_keys(uint64_t down, uint64_t up);
void hid_keys_init(void);

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
static void *taken_over(const char *name) {
    unsigned long bytes;
    const hle_force_ent *e = DM_TABLE_GET(swforce, &bytes);
    for (size_t i = 0; i < bytes / sizeof *e; i++)
        if (!strcmp(e[i].name, name)) return e[i].fn;
    abort();
}
static npad_state pad(void) {
    npad_state s;
    CHECK(full_keys(&s, 1, &(uint32_t){0}) == 1 && s.attributes == CONNECTED);
    return s;
}

static void controllers(void) {
    npad_state s = pad(), other;
    CHECK(s.buttons == 0 && s.lx == 0);
    dm_input_set(DM_BTN_A, 0, 0, 0, 0);
    dm_input_set(0, 0, 0, 0, 0);
    CHECK(pad().buttons == DM_BTN_A && pad().buttons == 0);   // pressed and let go between two reads
    dm_input_set(DM_BTN_B, 0, 0, 5, 0);
    dm_pad_set(DM_BTN_X, 32767, 32767, 9, 9);
    s = pad();
    CHECK((s.buttons & 0xffff) == (DM_BTN_B | DM_BTN_X) && s.rx == 5 && s.ry == 0 && s.lx == s.ly && abs(s.lx - 23169) <= 1);
    CHECK(s.buttons & DM_BTN_STICK_L_UP && s.buttons & DM_BTN_STICK_L_RIGHT);
    int64_t before = s.sampling;
    none_connected(&other, 1);
    CHECK(other.buttons == 0 && other.attributes == 0 && other.sampling == before + 1 && npad_style(&(uint32_t){0}) == STYLE_FULL_KEY && !npad_style(&(uint32_t){0x20}));
    full_key(&other, &(uint32_t){1});
    CHECK(other.buttons == 0 && other.attributes == 0);
    dm_input_set(0, 0, 0, 0, 0);
    dm_pad_set(0, 0, 0, 0, 0);
    pad();
}
typedef struct { int64_t sampling; int32_t count, _pad; struct { int64_t since; uint32_t attributes; int32_t finger, x, y, _a[4]; } touch[16]; } screen;
static screen read_screen(void) {
    screen s;
    CHECK(((int (*)(void *, int))taken_over("_ZN2nn3hid20GetTouchScreenStatesILm16EEEiPNS0_16TouchScreenStateIXT_EEEi"))(&s, 1) == 1);
    return s;
}
static void script(void) {
    g_seconds = 10;
    npad_state s = pad();
    CHECK((s.buttons & 0xffff) == DM_BTN_A && s.lx == -32767);
    g_seconds = 11;
    CHECK((pad().buttons & 0xffff) == DM_BTN_A && pad().lx == 0);
    g_seconds = 15;
    g_frame = 111;
    CHECK(pad().buttons == DM_BTN_B);
    g_frame = 112;
    hid_cmd_keys(hid_key_mask("ZR") | hid_key_mask("RSU"), 0);
    s = pad();
    CHECK((s.buttons & 0xffff) == DM_BTN_ZR && s.ry == 32767 && !hid_key_mask("NONE"));
    hid_cmd_keys(0, ~0ull);
    CHECK(pad().buttons == 0 && read_screen().count == 0);
    g_seconds = 20;
    pad();
    screen t = read_screen();
    CHECK(t.count == 1 && t.touch[0].x == 960 && t.touch[0].y == 270 && t.touch[0].attributes == 1);
    g_seconds = 21;
    pad();
    CHECK(read_screen().touch[0].attributes == 2 && read_screen().count == 0);
}
static void touches(void) {
    dm_touch a = {3, 0.5f, 0.5f}, b = {3, 0.999f, 1};
    dm_touch_screen(1280, 720);
    dm_touch_set(&a, 1);
    dm_touch_set(NULL, 0);          // gone before the game looked: it is told both all the same
    screen s = read_screen();
    CHECK(s.count == 1 && s.touch[0].finger == 3 && s.touch[0].x == 640 && s.touch[0].y == 360 && s.touch[0].attributes == 1);
    dm_touch_set(&b, 1);            // and down again before its end was told
    s = read_screen();
    CHECK(s.touch[0].attributes == 2 && s.touch[0].x == 640);
    s = read_screen();
    CHECK(s.touch[0].attributes == 1 && s.touch[0].x == 1278 && s.touch[0].y == 719 && read_screen().touch[0].attributes == 0);
    dm_touch two[2] = {{0, 0, 0}, {3, 0, 0}};
    dm_touch_set(two, 2);
    screen small;
    memset(&small, 7, sizeof small);
    ((void (*)(void *))taken_over("_ZN2nn3hid19GetTouchScreenStateILm1EEEvPNS0_16TouchScreenStateIXT_EEE"))(&small);
    CHECK(small.count == 1 && small.touch[0].finger == 0 && small.touch[1].x == 0x07070707);
}
static void motors(void) {
    uint32_t h[2] = {0}, npad = 0, none = 0x20;
    float out[2][4];
    CHECK(motor_handles(h, 2, &npad, 1) == 2 && h[0] == 3 && h[1] == 0x10003 && motor_handles(h, 1, &npad, 1) == 1 && motor_handles(h, 2, &npad, 3) == 0);
    CHECK(sensor_handles(h, 2, &npad, 1) == 1 && h[0] == 0x20003 && motor_handles(h, 2, &none, 0x10) == 1 && h[0] == 0x12007);
    motor_send(&(uint32_t){3}, &(vibration){2, 100, 0.25f, 300});
    motor_send(&(uint32_t){3}, &(vibration)SILENT);
    motor_send(&(uint32_t){0x2004}, &(vibration){1, 1, 1, 1});   // another style's
    CHECK(dm_vibration_take(out) && out[0][0] == 1 && out[0][1] == 100 && out[0][2] == 0.25f && out[1][0] == 0);   // a pulse shorter than the wait for the next look
    CHECK(!dm_vibration_take(out));
    motor_send(&(uint32_t){0x10003}, &(vibration){0.5f, 160, 0, 320});
    vibration now;
    motor_value(&now, &(uint32_t){0x10003});
    CHECK(now.low == 0.5f && dm_vibration_take(out) && dm_vibration_take(out) && out[1][0] == 0.5f);
    g_focus = 2;
    CHECK(!dm_vibration_take(out));
    g_focus = 1;
    CHECK(!dm_vibration_take(out));
}
int main(void) {
    hid_keys_init();
    controllers();
    script();
    touches();
    motors();
    printf("t_input: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
