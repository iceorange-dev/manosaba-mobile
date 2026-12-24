// What a front end gives the host: front/front_mac.m, ios/Sources/front_ios.m, android/front_android.c, android/front_headless.c.
#pragma once
#include <stdint.h>
void front_run(void (*guest)(void));      // runs the guest; with a window, on a thread of its own
void *front_metal_layer(void);            // the CAMetalLayer the picture goes to, NULL without a window
// The system keyboard; blocks the calling thread. UTF-8; max_chars in UTF-16 units, 0: no limit. 1 with the text in out, 0 cancelled, -1 nothing shown
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap);
void front_save_failed(int err);          // a save was refused (errno); the last one is unchanged. On the game's thread: must not wait

void dm_host_load(void);                  // main.c: loads the game's modules, once; a front end may start it early on a thread of its own

// The touch screen (hle_touch.c), any thread: all the fingers, whenever one changes. id: a slot 0-15 kept from down to up; x, y in [0, 1) of the picture
typedef struct { uint32_t id; float x, y; } dm_touch;
void dm_touch_set(const dm_touch *t, int n);
void dm_touch_screen(int w, int h);       // the picture's size in pixels, which the game's touch coordinates follow
