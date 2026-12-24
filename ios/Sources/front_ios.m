// The iOS front end (host/front.h): the view the game presents to, touches, the settings panel, the system keyboard, and what the app's coming and going
// means for the host.
#import <AVFoundation/AVFoundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/sysctl.h>
#include "app.h"
#include "cloud.h"
#include "dm_input.h"
#include "fit_rect.h"
#include "front.h"
#include "game.h"
#include "hle.h"

static CAMetalLayer *g_layer;
static CADisplayLink *g_rate;
static _Atomic int g_screen_hz;
void *front_metal_layer(void) { return (__bridge void *)g_layer; }
int front_ios_screen_hz(void) { return atomic_load(&g_screen_hz); }   // gfx/nvn/mtl/texdump.m

// ---------- The picture and its touches ----------
@interface DmPicture : UIView
- (void)liftAll;
@end
@implementation DmPicture { UITouch *_slot[16]; }   // a finger keeps the lowest free slot from down to up
+ (Class)layerClass { return CAMetalLayer.class; }
- (void)layoutSubviews {
    [super layoutSubviews]; CGSize s = self.bounds.size;
    g_layer.drawableSize = CGSizeMake(s.width * g_layer.contentsScale, s.height * g_layer.contentsScale);
}
- (void)push {
    dm_touch all[16]; int n = 0; CGSize s = self.bounds.size;
    for (int i = 0; i < 16; i++) if (_slot[i]) {
        CGPoint p = [_slot[i] locationInView:self];
        all[n++] = (dm_touch){(uint32_t)i, (float)fmin(fmax(p.x / s.width, 0), .99999), (float)fmin(fmax(p.y / s.height, 0), .99999)};
    }
    dm_touch_set(all, n);
}
- (void)replace:(UITouch *)old with:(UITouch *)new { for (int i = 0; i < 16; i++) if (_slot[i] == old) { _slot[i] = new; return; } }
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)e {
    (void)e; for (UITouch *t in touches) [self replace:nil with:t]; [self push];
}
- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)e { (void)touches; (void)e; [self push]; }
- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)e {
    (void)e; for (UITouch *t in touches) [self replace:t with:nil]; [self push];
}
- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)e { [self touchesEnded:touches withEvent:e]; }
- (void)liftAll { for (int i = 0; i < 16; i++) _slot[i] = nil; [self push]; }
@end
static DmPicture *g_picture;

// The picture in black bars at the game's shape, clear of the camera's cutout (host/fit_rect.h). Laid out again when the iPhone Duo is opened or closed,
// which moves the window to its other display, and when it is turned round, which moves the cutout to the other corner
@interface DmBars : UIView
@end
@implementation DmBars
- (int)cutouts:(dm_rect *)out on:(UIScreen *)screen {
    int n = 0;
    if (@available(iOS 27.1, *)) for (UIViewReservedRegion *r in [self reservedRegionsOfKind:[UIViewReservedRegionKind occlusionRegionKind]])
        if (r.active && n < DM_FIT_MAX_AVOID) { CGRect f = r.frame; out[n++] = (dm_rect){f.origin.x, f.origin.y, f.size.width, f.size.height}; }
    if (n) return n;
    char hw[64] = ""; size_t size = sizeof hw; sysctlbyname("hw.machine", hw, &size, NULL, 0);
    CGSize px = screen.nativeBounds.size, s = self.bounds.size; UIEdgeInsets in = self.safeAreaInsets;
    return dm_known_cutout(hw, (unsigned)px.width, (unsigned)px.height, s.width, s.height, in.left, in.right, out);
}
- (void)layoutSubviews {
    [super layoutSubviews]; UIScreen *screen = self.window.windowScene.screen; CGSize s = self.bounds.size, px = screen.nativeBounds.size;
    dm_rect cut[DM_FIT_MAX_AVOID];
    if (!screen) return;
    dm_rect r = dm_fit_rect((dm_rect){0, 0, s.width, s.height}, (double)dm_game.screen_w / dm_game.screen_h, cut, [self cutouts:cut on:screen]);
    g_picture.frame = CGRectMake(r.x, r.y, r.w, r.h);
    atomic_store(&g_screen_hz, (int)screen.maximumFramesPerSecond);
    if (app_renders_native) dm_game_native_screen((unsigned)px.width, (unsigned)px.height);
}
- (void)safeAreaInsetsDidChange { [super safeAreaInsetsDidChange]; [self setNeedsLayout]; }
@end

@interface DmPanel : UIViewController
+ (void)open;
@end
UIView *front_ios_view(UIScreen *screen) {
    DmBars *bars = [DmBars new]; bars.backgroundColor = UIColor.blackColor;
    g_picture = [DmPicture new]; g_picture.multipleTouchEnabled = YES; [bars addSubview:g_picture];
    g_layer = (CAMetalLayer *)g_picture.layer; g_layer.device = MTLCreateSystemDefaultDevice(); g_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    g_layer.contentsScale = screen.nativeScale;
    UITapGestureRecognizer *three = [[UITapGestureRecognizer alloc] initWithTarget:DmPanel.class action:@selector(open)];
    three.numberOfTouchesRequired = 3; three.cancelsTouchesInView = NO; [bars addGestureRecognizer:three];   // (the game gets the touches too)
    dm_gamepad_start();
    return bars;
}

// ---------- Other screens over the game ----------
static UIViewController *top_controller(void) {
    UIViewController *c = g_picture.window.rootViewController;
    while (c.presentedViewController) c = c.presentedViewController;
    return c;
}

// The settings page's choices while the game runs, opened by a three-finger tap. They are the same user defaults: the frame rate, MetalFX and the frame
// rate line apply at once, the render resolution at the next launch
@implementation DmPanel
+ (void)open {
    if ([top_controller() isKindOfClass:self]) return;
    DmPanel *p = [DmPanel new]; p.modalPresentationStyle = UIModalPresentationOverFullScreen;
    p.modalTransitionStyle = UIModalTransitionStyleCrossDissolve;
    [top_controller() presentViewController:p animated:YES completion:nil];
}
static UIView *row(NSString *title, UIView *control) {
    UILabel *l = [UILabel new]; l.text = title; l.textColor = UIColor.whiteColor; l.font = [UIFont systemFontOfSize:15];
    UIStackView *r = [[UIStackView alloc] initWithArrangedSubviews:@[l, control]]; r.spacing = 12; r.alignment = UIStackViewAlignmentCenter;
    return r;
}
static UIView *toggle(NSString *title, NSString *key) {
    UISwitch *s = [UISwitch new]; s.on = [NSUserDefaults.standardUserDefaults boolForKey:key];
    [s addAction:[UIAction actionWithHandler:^(UIAction *a) { [NSUserDefaults.standardUserDefaults setBool:((UISwitch *)a.sender).on forKey:key]; }]
        forControlEvents:UIControlEventValueChanged];
    return row(title, s);
}
static UIView *choice(NSString *title, NSString *key, NSArray<NSString *> *names, NSArray<NSNumber *> *values) {
    UISegmentedControl *c = [[UISegmentedControl alloc] initWithItems:names];
    c.selectedSegmentIndex = (NSInteger)[values indexOfObject:@([NSUserDefaults.standardUserDefaults integerForKey:key])];
    [c addAction:[UIAction actionWithHandler:^(UIAction *a) {
        [NSUserDefaults.standardUserDefaults setInteger:values[(NSUInteger)((UISegmentedControl *)a.sender).selectedSegmentIndex].integerValue forKey:key];
        }] forControlEvents:UIControlEventValueChanged];
    return row(title, c);
}
- (void)viewDidLoad {
    [super viewDidLoad]; self.view.backgroundColor = [UIColor colorWithWhite:0 alpha:0.75];
    __weak DmPanel *me = self;
    UIButton *done = [UIButton systemButtonWithPrimaryAction:[UIAction actionWithTitle:@"Done" image:nil identifier:nil handler:^(UIAction *a) {
        (void)a; [me dismissViewControllerAnimated:YES completion:nil]; }]];
    UIStackView *rows = [[UIStackView alloc] initWithArrangedSubviews:@[
        choice(@"Frame rate", @"dm.fps", @[@"60", @"30"], @[@60, @30]), toggle(@"Hold 30 fps when hot", @"dm.hot_hold"),
        choice(@"Render resolution (next launch)", @"dm.render_height", @[@"Game", @"Native", @"900", @"720", @"540"], @[@0, @-1, @900, @720, @540]),
        toggle(@"MetalFX upscaling", @"dm.metalfx"), toggle(@"Show frame rate", @"dm.perf_line"), done]];
    rows.axis = UILayoutConstraintAxisVertical; rows.spacing = 12; rows.translatesAutoresizingMaskIntoConstraints = NO; [self.view addSubview:rows];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[[rows.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [rows.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
        [rows.widthAnchor constraintEqualToConstant:480]]];
}
@end

int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    (void)max_chars;   // (hle_swkbd.c cuts the text)
    dispatch_semaphore_t done = dispatch_semaphore_create(0); __block NSString *text = nil;
    NSString *head = title && *title ? @(title) : @"Enter text", *message = @(sub ?: ""), *hint = @(guide ?: ""), *start = @(initial ?: "");
    dispatch_async(dispatch_get_main_queue(), ^{
        UIAlertController *a = [UIAlertController alertControllerWithTitle:head message:message preferredStyle:UIAlertControllerStyleAlert];
        __weak UIAlertController *wa = a;
        [a addTextFieldWithConfigurationHandler:^(UITextField *f) {
            f.text = start; f.placeholder = hint; f.clearButtonMode = UITextFieldViewModeWhileEditing; }];
        [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *x) {
            (void)x; dispatch_semaphore_signal(done); }]];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) {
            (void)x; text = wa.textFields[0].text; dispatch_semaphore_signal(done); }]];
        [top_controller() presentViewController:a animated:YES completion:nil];
    });
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    if (!text) return 0;
    strlcpy(out, text.UTF8String, (size_t)out_cap);
    return 1;
}
void front_save_failed(int err) {
    LOG("[red] front: the game could not save: %s", strerror(err));
    dispatch_async(dispatch_get_main_queue(), ^{
        UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Not enough storage" message:@"The game could not save its progress."
                                                             preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        [top_controller() presentViewController:a animated:YES completion:nil];
    });
}

// ---------- The app's life ----------
static bool g_away, g_interrupted;   // two reasons for silence: the background, and a call or an alarm
static void sound(void) { dm_audio_suspend(g_away || g_interrupted); }
void front_ios_event(scene_event e) {   // (tools/lifecycle_check.py reads these lines)
    static const char *const names[] = {"sceneWillResignActive", "sceneDidEnterBackground", "sceneWillEnterForeground", "sceneDidBecomeActive"};
    LOG("front: %s (guest clock %.3f s, audio callbacks %llu)", names[e], guest_ns() / 1e9, (unsigned long long)dm_audio_render_calls());
    switch (e) {
    case SCENE_RESIGNS: [g_picture liftAll]; dm_gamepad_release_all(); dm_focus_set(2); break;
    case SCENE_LEAVES:
        g_away = true;
        dm_focus_set(3); sound(); dm_cloud_background(); guest_clock_freeze_for(1, 1); dm_gfx_suspend(1); break;
    // iOS does not promise the end of an interruption that began in the background; if the sound is really still taken, starting it fails harmlessly
    case SCENE_RETURNS:
        g_away = g_interrupted = false;
        dm_cloud_foreground(); dm_gfx_suspend(0); guest_clock_freeze_for(1, 0); sound(); dm_focus_set(2); break;
    case SCENE_ACTIVE: dm_focus_set(1); sound(); break;
    }
}
static void audio_session(void) {
    AVAudioSession *s = AVAudioSession.sharedInstance; NSError *error = nil;
    // With the silent switch on, too, and beside other apps' sound; the game's own rate, and buffers short enough for the few frames it queues
    [s setCategory:AVAudioSessionCategoryPlayback withOptions:AVAudioSessionCategoryOptionMixWithOthers error:nil];
    [s setPreferredSampleRate:48000 error:nil]; [s setPreferredIOBufferDuration:0.005 error:nil];
    if (![s setActive:YES error:&error]) LOG("[red] front: the audio session did not start: %s", error.localizedDescription.UTF8String);
}
static void after(double seconds, dispatch_block_t block) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), block);
}
void front_ios_start(void) {
    UIApplication.sharedApplication.idleTimerDisabled = YES;
    audio_session();
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter; NSOperationQueue *main = NSOperationQueue.mainQueue;
    [nc addObserverForName:AVAudioSessionInterruptionNotification object:nil queue:main usingBlock:^(NSNotification *n) {
        g_interrupted = [n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] == AVAudioSessionInterruptionTypeBegan;
        LOG("front: audio interruption %s", g_interrupted ? "began" : "ended");
        if (!g_interrupted) [AVAudioSession.sharedInstance setActive:YES error:nil];
        sound(); }];
    [nc addObserverForName:AVAudioSessionMediaServicesWereResetNotification object:nil queue:main usingBlock:^(NSNotification *n) {
        (void)n; LOG("front: the audio services were reset"); audio_session(); dm_audio_reset(); }];
    double at, away; const char *test = getenv("DM_TEST_BG");   // <seconds>,<length>: to the background and back (ios/run.sh lifecycle)
    if (test && sscanf(test, "%lf,%lf", &at, &away) == 2) {
        after(at, ^{ front_ios_event(SCENE_RESIGNS); front_ios_event(SCENE_LEAVES); });
        after(at + away, ^{ front_ios_event(SCENE_RETURNS); front_ios_event(SCENE_ACTIVE); });
    }
}
@interface DmRate : NSObject
@end
@implementation DmRate
- (void)tick { }
@end
void front_ios_frame_rate(int fps) {   // a ProMotion screen would run at 120 Hz, which the game's frames do not divide evenly
    if (!g_rate) {
        g_rate = [CADisplayLink displayLinkWithTarget:[DmRate new] selector:@selector(tick)];
        [g_rate addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
    g_rate.preferredFrameRateRange = CAFrameRateRangeMake((float)fps, (float)fps, (float)fps);
}

void front_run(void (*guest)(void)) {
    sigset_t all; sigfillset(&all); pthread_sigmask(SIG_UNBLOCK, &all, NULL);   // UIKit's threads block SIGALRM, which the crash report needs
    guest();
}
