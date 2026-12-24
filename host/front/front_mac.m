// The Mac's front end, for development: without DM_WINDOW=1 the game runs with no window; with it, in a window with the keyboard, the mouse as a finger
// and a game controller. Keys: WASD left stick, arrows D-pad, J K U I = A B X Y, Q E L R, Z C ZL ZR, F G stick presses, Return +, Tab -, Space A.
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include "config.h"
#include "dm.h"
#include "dm_input.h"
#include "front.h"
#include "game.h"
#include "hle.h"

static CAMetalLayer *g_layer;
void *front_metal_layer(void) { return (__bridge void *)g_layer; }
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    (void)title; (void)sub; (void)guide; (void)initial; (void)max_chars; (void)out; (void)out_cap; return -1;
}

static uint64_t button_of(unsigned short key) {
    switch (key) {
    case 38: case 49: return DM_BTN_A;   case 40: return DM_BTN_B;   case 32: return DM_BTN_X;   case 34: return DM_BTN_Y;
    case 3: return DM_BTN_LS;            case 5: return DM_BTN_RS;   case 12: return DM_BTN_L;   case 14: return DM_BTN_R;
    case 6: return DM_BTN_ZL;            case 8: return DM_BTN_ZR;   case 36: return DM_BTN_PLUS; case 48: return DM_BTN_MINUS;
    case 123: return DM_BTN_LEFT;        case 126: return DM_BTN_UP; case 124: return DM_BTN_RIGHT; case 125: return DM_BTN_DOWN;
    default: return 0;
    }
}

@interface DmView : NSView <NSWindowDelegate>
@end
@implementation DmView { uint64_t _buttons; BOOL _w, _a, _s, _d; }
- (CALayer *)makeBackingLayer { return g_layer; }
- (BOOL)acceptsFirstResponder { return YES; }
- (void)layout { [super layout]; g_layer.drawableSize = [self convertSizeToBacking:self.bounds.size]; }
- (void)key:(NSEvent *)e down:(BOOL)down {
    switch (e.keyCode) {
    case 13: _w = down; break;
    case 0: _a = down; break;
    case 1: _s = down; break;
    case 2: _d = down; break;
    default: _buttons = down ? _buttons | button_of(e.keyCode) : _buttons & ~button_of(e.keyCode);
    }
    dm_input_set(_buttons, (_d - _a) * DM_STICK_MAX, (_w - _s) * DM_STICK_MAX, 0, 0);
}
- (void)keyDown:(NSEvent *)e { [self key:e down:YES]; }
- (void)keyUp:(NSEvent *)e { [self key:e down:NO]; }
- (void)touch:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil]; NSSize b = self.bounds.size;
    dm_touch_set(&(dm_touch){0, (float)fmin(fmax(p.x / b.width, 0), .99999), (float)fmin(fmax(1 - p.y / b.height, 0), .99999)}, 1);
}
- (void)mouseDown:(NSEvent *)e { [self touch:e]; }
- (void)mouseDragged:(NSEvent *)e { [self touch:e]; }
- (void)mouseUp:(NSEvent *)e { (void)e; dm_touch_set(NULL, 0); }
- (BOOL)windowShouldClose:(NSWindow *)w { (void)w; dm_host_shutdown("the window's close button"); return NO; }
- (void)windowDidBecomeKey:(NSNotification *)n { (void)n; dm_focus_set(1); }
- (void)windowDidResignKey:(NSNotification *)n {
    (void)n; dm_focus_set(2); _buttons = 0; _w = _a = _s = _d = NO;   // (a key let go of elsewhere never reports it)
    dm_input_set(0, 0, 0, 0, 0); dm_gamepad_release_all();
}
@end

static void *guest_thread(void *guest) { crash_thread_init(); ((void (*)(void))guest)(); exit(0); }
void front_run(void (*guest)(void)) {
    if (!dm_cfg()->window) { guest(); return; }
    [NSApplication sharedApplication].activationPolicy = NSApplicationActivationPolicyRegular;
    g_layer = [CAMetalLayer layer]; g_layer.device = MTLCreateSystemDefaultDevice(); g_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1280, 720)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered defer:NO];
    DmView *v = [DmView new]; v.wantsLayer = YES;
    w.title = @(dm_game.title); w.contentAspectRatio = NSMakeSize(16, 9); w.contentView = v; w.delegate = v;
    [w center]; [w makeKeyAndOrderFront:nil]; [w makeFirstResponder:v]; [NSApp activateIgnoringOtherApps:YES];
    // no App Nap
    static id awake;
    awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical reason:@"game running"];
    (void)awake;
    dm_gamepad_start();
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64u << 20);
    pthread_t t; if (pthread_create(&t, &a, guest_thread, (void *)guest)) die("cannot start the guest's main thread");
    [NSApp run];
}
