// The app's front end (host/front.h): the window for the swapchain, the activity's lifecycle, touches and controllers, the frame rate. All of the
// activity's callbacks and the input arrive on the main thread.
#include "app.h"
#include "dm.h"
#include "front.h"
#include "game.h"
#include "hle.h"
#include "input_map.h"
#include "settings.h"
#include <android/input.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <android/thermal.h>
#include <stdatomic.h>

void mtl_fps_set(int fps);                   // gfx/nvn/vk/vk_present.c
void vk_window_gone(void);
ANativeWindow *front_android_window(void);   // ... which draws to this

// ---------- Frame rate: the player's, 30 while the phone is hot enough to throttle visibly ----------
static _Atomic int g_heat;
static void fps_apply(void) {
    player_settings p = settings_now(); bool held = p.cool_when_hot && atomic_load(&g_heat) >= ATHERMAL_STATUS_SEVERE; int fps = held ? 30 : p.fps;
    LOG("front: %d fps%s", fps, held ? " (the phone is hot)" : ""); mtl_fps_set(fps);
}
static void on_heat(void *unused, AThermalStatus s) { if (atomic_exchange(&g_heat, s) != (int)s) fps_apply(); }   // (a binder thread)
void front_android_settings_changed(void) { fps_apply(); }

// ---------- The host's side ----------
static void *guest_main(void *guest) { ((void (*)(void))guest)(); return NULL; }
void front_run(void (*guest)(void)) {
    AThermalManager *m = AThermal_acquireManager();
    if (m) { atomic_store(&g_heat, AThermal_getCurrentThermalStatus(m)); AThermal_registerThermalStatusListener(m, on_heat, NULL); }
    fps_apply();
    // The guest asks for its stack's range, which must hold for as long as it runs: a thread's stack does not grow
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 16u << 20); pthread_t th;
    if (pthread_create(&th, &a, guest_main, (void *)guest)) die("cannot start the guest's main thread");
    pthread_join(th, NULL);
}
void *front_metal_layer(void) { return NULL; }
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    LOG("[red] front: the game asked for text (\"%s\"): there is no keyboard on Android yet", title ? title : ""); return -1;
}
void front_save_failed(int err) { LOG("[red] front: a save failed (errno %d)", err); app_dialog("Not enough storage", "The game could not save its progress."); }

// ---------- Window ----------
static _Atomic(ANativeWindow *) g_win;
ANativeWindow *front_android_window(void) { return atomic_load(&g_win); }
static void on_window(ANativeActivity *a, ANativeWindow *w) { atomic_store(&g_win, w); }
static void on_window_gone(ANativeActivity *a, ANativeWindow *w) { atomic_store(&g_win, NULL); vk_window_gone(); }

// ---------- Input ----------
static struct { uint64_t keys, axes; int32_t stick[4]; } g_pad;   // every controller moves the game's one
static uint32_t g_fingers;                                        // pointer IDs that went down in the picture: the game's
static void pad_set(void) { dm_pad_set(g_pad.keys | g_pad.axes, g_pad.stick[0], g_pad.stick[1], g_pad.stick[2], g_pad.stick[3]); }
static void let_go(void) { memset(&g_pad, 0, sizeof g_pad); pad_set(); g_fingers = 0; dm_touch_set(NULL, 0); }   // what is held never reports its release

static bool finger(const AInputEvent *e, size_t p, dm_touch *t) {
    ANativeWindow *w = front_android_window(); if (!w) return false;
    input_rect r = input_picture((float)ANativeWindow_getWidth(w), (float)ANativeWindow_getHeight(w), (float)dm_game.screen_w / (float)dm_game.screen_h);
    *t = (dm_touch){(uint32_t)AMotionEvent_getPointerId(e, p), AMotionEvent_getX(e, p), AMotionEvent_getY(e, p)}; return input_touch(r, &t->x, &t->y);
}
static void touch_event(const AInputEvent *e) {
    int32_t action = AMotionEvent_getAction(e), kind = action & AMOTION_EVENT_ACTION_MASK; size_t n = AMotionEvent_getPointerCount(e), held = 0;
    size_t which = (size_t)(action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT; dm_touch t, all[16];
    bool down = kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN;
    if (kind == AMOTION_EVENT_ACTION_POINTER_DOWN && n == 3) app_panel_open();
    if (down && finger(e, which, &t)) g_fingers |= 1u << t.id;
    if (kind == AMOTION_EVENT_ACTION_POINTER_UP) g_fingers &= ~(1u << AMotionEvent_getPointerId(e, which));
    if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_CANCEL) g_fingers = 0;
    for (size_t p = 0; p < n && held < 16; p++) { finger(e, p, &t); if (g_fingers >> t.id & 1) all[held++] = t; }
    dm_touch_set(all, (int)held);
}
static void joystick_event(const AInputEvent *e) {
    float axis[10]; static const int32_t from[10] = {AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y, AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, AMOTION_EVENT_AXIS_HAT_X,
        AMOTION_EVENT_AXIS_HAT_Y, AMOTION_EVENT_AXIS_LTRIGGER, AMOTION_EVENT_AXIS_BRAKE, AMOTION_EVENT_AXIS_RTRIGGER, AMOTION_EVENT_AXIS_GAS};
    for (int i = 0; i < 10; i++) axis[i] = AMotionEvent_getAxisValue(e, from[i], 0);
    for (int i = 0; i < 4; i++) g_pad.stick[i] = input_stick(i % 2 ? -axis[i] : axis[i]);   // (Android's y grows downwards)
    g_pad.axes = input_axes(axis[4], axis[5], fmaxf(axis[6], axis[7]), fmaxf(axis[8], axis[9])); pad_set();
}
static bool key_event(const AInputEvent *e) {
    int32_t key = AKeyEvent_getKeyCode(e); bool down = AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_DOWN; uint64_t button = input_key(key);
    if (key == AKEYCODE_BACK) { if (!down) app_panel_open(); return true; }   // (it would finish the activity)
    if (!button) return false;
    g_pad.keys = down ? g_pad.keys | button : g_pad.keys & ~button; pad_set(); return true;
}
static bool input_event(const AInputEvent *e) {
    int32_t source = AInputEvent_getSource(e);
    if (AInputEvent_getType(e) == AINPUT_EVENT_TYPE_KEY) return key_event(e);
    if ((source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) joystick_event(e);
    else if ((source & AINPUT_SOURCE_TOUCHSCREEN) == AINPUT_SOURCE_TOUCHSCREEN) touch_event(e);
    else return false;
    return true;
}
static int on_input(int fd, int events, void *queue) {
    for (AInputEvent *e; AInputQueue_getEvent(queue, &e) >= 0;) if (!AInputQueue_preDispatchEvent(queue, e)) AInputQueue_finishEvent(queue, e, input_event(e));
    return 1;
}
static void on_queue(ANativeActivity *a, AInputQueue *q) { AInputQueue_attachLooper(q, ALooper_forThread(), ALOOPER_POLL_CALLBACK, on_input, q); }
static void on_queue_gone(ANativeActivity *a, AInputQueue *q) { AInputQueue_detachLooper(q); }

// ---------- Lifecycle ----------
static bool g_away;   // in the background: the guest's clock, the sound and the pictures stand still
static void away(bool on) {
    if (on == g_away) return;
    g_away = on;
    if (on) { dm_focus_set(3); dm_audio_suspend(1); guest_clock_freeze_for(1, 1); dm_gfx_suspend(1); }
    else { dm_gfx_suspend(0); guest_clock_freeze_for(1, 0); dm_audio_suspend(0); dm_focus_set(2); }
}
static void on_start(ANativeActivity *a) { away(false); }
static void on_resume(ANativeActivity *a) { dm_focus_set(1); }
static void on_pause(ANativeActivity *a) { let_go(); dm_focus_set(2); }
static void on_stop(ANativeActivity *a) { away(true); }
static void on_destroy(ANativeActivity *a) { dm_host_shutdown("the activity finished"); }
static void on_focus(ANativeActivity *a, int focused) { if (focused) app_bars_hide(); }

void front_android_install(ANativeActivity *a) {
    ANativeActivityCallbacks *c = a->callbacks;
    c->onStart = on_start; c->onResume = on_resume; c->onPause = on_pause; c->onStop = on_stop; c->onDestroy = on_destroy; c->onWindowFocusChanged = on_focus;
    c->onNativeWindowCreated = on_window; c->onNativeWindowDestroyed = on_window_gone; c->onInputQueueCreated = on_queue; c->onInputQueueDestroyed = on_queue_gone;
}
