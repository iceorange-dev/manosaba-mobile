// What the app's sources call of each other and of the graphics layer.
#pragma once
#import <UIKit/UIKit.h>
#include <fcntl.h>
#include <stdbool.h>
#include "dm.h"

typedef enum { SCENE_RESIGNS, SCENE_LEAVES, SCENE_RETURNS, SCENE_ACTIVE } scene_event;

// main.m
extern bool app_renders_native;                  // the setting "Native", as the game started with it
static inline NSString *app_folder(NSSearchPathDirectory which) { return NSSearchPathForDirectoriesInDomains(which, NSUserDomainMask, YES)[0]; }
static inline NSString *app_log_file(void) { char p[PATH_MAX]; return fcntl(STDERR_FILENO, F_GETPATH, p) ? nil : @(p); }   // renamed while it is open
NSString *app_device_line(void);
// front_ios.m, main thread
UIView *front_ios_view(UIScreen *screen);        // the game's picture, in black bars
void front_ios_start(void);                      // the host starts: the audio session, no auto-lock
void front_ios_event(scene_event e);
void front_ios_frame_rate(int fps);              // what a ProMotion screen is asked for
// overlay.m, export.m
void app_overlay_attach(UIView *game);
void app_export_logs(UIViewController *from);
// gfx/nvn
int dm_perf_line(char *out, size_t n);
unsigned long long mtl_gpu_allocated_mb(void);
void mtl_fps_set(int fps);
void mtl_upscale_set(int on);
