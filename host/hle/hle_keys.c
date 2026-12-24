// Scripted input: DM_KEYS="A@8,LSU@12+0.5,A@f3600,T0.5:0.4@20" (key@seconds[+how long], at a presented frame with f, T<x>:<y> a finger on the picture)
// and the keys the command channel holds down.
#include "hle_local.h"
#include "dm_input.h"
#include "front.h"

// Keys are the buttons' bits and, where nn::hid has none for a button, the sticks pushed all the way
enum {
    KEY_RSL = 1u << 16, KEY_RSR = 1u << 17, KEY_RSU = 1u << 18, KEY_RSD = 1u << 19, KEY_LSL = 1u << 24, KEY_LSR = 1u << 25, KEY_LSU = 1u << 26,
    KEY_LSD = 1u << 27, BUTTONS = 0xffff,
};
static const struct { const char *name; uint32_t key; } k_keys[] = {
    {"A", DM_BTN_A}, {"B", DM_BTN_B}, {"X", DM_BTN_X}, {"Y", DM_BTN_Y}, {"LS", DM_BTN_LS}, {"RS", DM_BTN_RS}, {"L", DM_BTN_L}, {"R", DM_BTN_R},
    {"ZL", DM_BTN_ZL}, {"ZR", DM_BTN_ZR}, {"PLUS", DM_BTN_PLUS}, {"MINUS", DM_BTN_MINUS}, {"LEFT", DM_BTN_LEFT}, {"UP", DM_BTN_UP},
    {"RIGHT", DM_BTN_RIGHT}, {"DOWN", DM_BTN_DOWN}, {"LSL", KEY_LSL}, {"LSR", KEY_LSR}, {"LSU", KEY_LSU}, {"LSD", KEY_LSD}, {"RSL", KEY_RSL},
    {"RSR", KEY_RSR}, {"RSU", KEY_RSU}, {"RSD", KEY_RSD},
};
uint32_t hid_key_mask(const char *name) {   // 0: no such key
    for (size_t i = 0; i < sizeof k_keys / sizeof *k_keys; i++)
        if (!strcmp(name, k_keys[i].name)) return k_keys[i].key;
    return 0;
}

typedef enum { ITEM_KEY, ITEM_TOUCH } item_kind;
typedef struct {
    item_kind kind;
    union { uint32_t key; struct { float x, y; }; };
    bool in_frames;
    double from, to;   // seconds from the start, or presented frames
} item;
enum { MAX_ITEMS = 256, MAX_FINGERS = 16 };
static item g_item[MAX_ITEMS];
static int g_items;
static uint64_t g_start_ns;

static item parse_item(const char *text) {
    char name[32];
    double at = 0, hold = 0;
    int n = sscanf(text, "%31[^@]@f%lf%lf", name, &at, &hold);
    item it = {.in_frames = n >= 2};
    if (!it.in_frames) n = sscanf(text, "%31[^@]@%lf%lf", name, &at, &hold);
    if (n < 2) die("DM_KEYS: \"%s\" is not key@seconds[+seconds] or key@f<frame>[+frames]", text);
    it.from = at;
    it.to = at + (n == 3 ? hold : it.in_frames ? 12 : 0.2);
    if (sscanf(name, "T%f:%f", &it.x, &it.y) == 2) it.kind = ITEM_TOUCH;
    else if (!(it.key = hid_key_mask(name))) die("DM_KEYS: no key \"%s\"", name);
    return it;
}
static void parse_script(void) {
    g_start_ns = now_ns();
    char *script = strdup(dm_cfg()->keys ? dm_cfg()->keys : ""), *rest;
    for (char *t = strtok_r(script, ",", &rest); t; t = strtok_r(NULL, ",", &rest)) {
        if (g_items == MAX_ITEMS) die("DM_KEYS: more than %d items", MAX_ITEMS);
        g_item[g_items++] = parse_item(t);
    }
    free(script);
}
void hid_keys_init(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, parse_script);
}

static _Atomic uint64_t g_held;   // by the command channel
void hid_cmd_keys(uint64_t down, uint64_t up) { atomic_fetch_or(&g_held, down); atomic_fetch_and(&g_held, ~up); }

static uint64_t script_keys(void) {   // held now; the script's fingers go to the touch screen when they change
    static _Atomic int fingers_down;
    double seconds = (double)(now_ns() - g_start_ns) / 1e9, frames = g_items ? (double)dm_nvn_frame_count() : 0;
    uint64_t keys = 0;
    dm_touch finger[MAX_FINGERS];
    int fingers = 0;
    for (const item *it = g_item; it < g_item + g_items; it++) {
        double now = it->in_frames ? frames : seconds;
        if (now < it->from || now >= it->to) continue;
        switch (it->kind) {
        case ITEM_KEY: keys |= it->key; break;
        case ITEM_TOUCH:
            if (fingers < MAX_FINGERS) finger[fingers] = (dm_touch){(uint32_t)fingers, it->x, it->y};
            fingers += fingers < MAX_FINGERS;
            break;
        }
    }
    if (atomic_exchange(&fingers_down, fingers) || fingers) dm_touch_set(finger, fingers);
    return keys;
}
static int32_t axis(uint64_t keys, uint32_t minus, uint32_t plus) { return keys & minus ? -DM_STICK_MAX : keys & plus ? DM_STICK_MAX : 0; }
pad_state dm_script_pad(void) {
    hid_keys_init();
    uint64_t keys = script_keys() | atomic_load(&g_held);
    return (pad_state){keys & BUTTONS, axis(keys, KEY_LSL, KEY_LSR), axis(keys, KEY_LSD, KEY_LSU), axis(keys, KEY_RSL, KEY_RSR), axis(keys, KEY_RSD, KEY_RSU)};
}
