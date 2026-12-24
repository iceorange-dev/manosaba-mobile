// nn::hid: the touch screen. The front end tells every change of the whole set of fingers (dm_touch_set); a finger that comes and goes between two reads
// of the game is still told as started, then as ended.
#include "hle_local.h"
#include "front.h"
#include "game.h"

typedef enum { FINGER_NONE, FINGER_NEW, FINGER_DOWN, FINGER_LIFTED_NEW, FINGER_LIFTED } finger_state;   // NEW: the game has not read its start yet
typedef struct { finger_state state; bool again; float x, y, next_x, next_y; } finger;                 // again: down once more before its end was read
enum { FINGERS = 16 };
static finger g_finger[FINGERS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static void finger_down(finger *f, float x, float y) {
    f->again = f->state == FINGER_LIFTED;
    if (f->again) { f->next_x = x; f->next_y = y; return; }
    f->state = f->state == FINGER_DOWN ? FINGER_DOWN : FINGER_NEW;
    f->x = x;
    f->y = y;
}
static void finger_up(finger *f) {
    f->again = false;
    if (f->state == FINGER_NEW) f->state = FINGER_LIFTED_NEW;
    if (f->state == FINGER_DOWN) f->state = FINGER_LIFTED;
}
void dm_touch_set(const dm_touch *t, int n) {
    HOLD(&g_lock);
    bool down[FINGERS] = {false};
    for (int i = 0; i < n; i++) {
        if (t[i].id >= FINGERS) continue;
        down[t[i].id] = true;
        finger_down(&g_finger[t[i].id], t[i].x, t[i].y);
    }
    for (int i = 0; i < FINGERS; i++)
        if (!down[i]) finger_up(&g_finger[i]);
}

// The game reads touches in pixels of its picture
static _Atomic int g_width, g_height;
void dm_touch_screen(int w, int h) { atomic_store(&g_width, w); atomic_store(&g_height, h); }
static int32_t pixel(float v, int size) { int32_t p = (int32_t)(v * (float)size); return p < 0 ? 0 : p < size ? p : size - 1; }

enum { TOUCH_START = 1, TOUCH_END = 2, DIAMETER = 30 };
typedef struct { int64_t since_last_ns; uint32_t attributes; int32_t finger, x, y, diameter_x, diameter_y, angle, _pad; } touch_state;
typedef struct { int64_t sampling; int32_t count, _pad; touch_state touch[FINGERS]; } touch_screen_state;
_Static_assert(sizeof(touch_state) == 0x28 && sizeof(touch_screen_state) == 0x290, "TouchScreenState<16>");

static uint32_t finger_read(finger *f) {   // what the game is told of it now; its state moves on
    switch (f->state) {
    case FINGER_NEW: f->state = FINGER_DOWN; return TOUCH_START;
    case FINGER_LIFTED_NEW: f->state = FINGER_LIFTED; return TOUCH_START;
    case FINGER_LIFTED:
        *f = f->again ? (finger){.state = FINGER_NEW, .x = f->next_x, .y = f->next_y} : (finger){0};
        return TOUCH_END;
    case FINGER_NONE: case FINGER_DOWN: return 0;
    }
}
static void read_screen(touch_screen_state *out) {
    static int64_t sampling;
    static uint64_t last_ns;
    int w = atomic_load(&g_width), h = atomic_load(&g_height);
    if (!w) { w = dm_game.screen_w; h = dm_game.screen_h; }
    *out = (touch_screen_state){0};
    HOLD(&g_lock);
    uint64_t now = guest_ns();
    out->sampling = ++sampling;
    for (int i = 0; i < FINGERS; i++) {
        finger *f = &g_finger[i];
        if (f->state == FINGER_NONE) continue;
        touch_state t = {last_ns ? (int64_t)(now - last_ns) : 0, 0, i, pixel(f->x, w), pixel(f->y, h), DIAMETER, DIAMETER, 0, 0};
        t.attributes = finger_read(f);
        out->touch[out->count++] = t;
    }
    last_ns = now;
}

// GetTouchScreenStates<N> and GetTouchScreenState<N>, for N touches at most
static int read_touches(touch_screen_state *out, int states, int32_t max) {
    if (states < 1) return 0;
    touch_screen_state s;
    read_screen(&s);
    if (s.count > max) s.count = max;
    memcpy(out, &s, offsetof(touch_screen_state, touch) + (size_t)max * sizeof(touch_state));
    return 1;
}
#define TOUCHES(n) \
    HLE_FORCE("_ZN2nn3hid20GetTouchScreenStatesILm" #n "EEEiPNS0_16TouchScreenStateIXT_EEEi", "the newest is all there is", int, touch_states_##n, \
              touch_screen_state *out, int states) { return read_touches(out, states, n); } \
    HLE_FORCE("_ZN2nn3hid19GetTouchScreenStateILm" #n "EEEvPNS0_16TouchScreenStateIXT_EEE", "the newest", void, touch_state_##n, \
              touch_screen_state *out) { read_touches(out, 1, n); }
TOUCHES(1) TOUCHES(2) TOUCHES(3) TOUCHES(4) TOUCHES(5) TOUCHES(6) TOUCHES(7) TOUCHES(8)
TOUCHES(9) TOUCHES(10) TOUCHES(11) TOUCHES(12) TOUCHES(13) TOUCHES(14) TOUCHES(15) TOUCHES(16)
