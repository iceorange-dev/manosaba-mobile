// The iOS app: its log, the player's settings, the game data, the host's start, and the app's and the scene's delegates.
// The log is Documents/boot.launch.txt until the app first comes to the foreground, then boot.txt (the one before kept as boot.previous.txt): iOS also
// starts the app by itself in the background, which must not replace the last session's log. The host starts in the foreground only.
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <os/proc.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include "app.h"
#include "cloud.h"
#include "envfile.h"
#include "front.h"
#include "game.h"
#include "lang.h"
#include "logstamp.h"
#include "native_size.h"
#include "nvn_pace.h"
#include "plat.h"
#include "romfs_validate.h"

int dm_main(int argc, char **argv);   // host/runtime/main.c
void svc_reserve_early(void);         // hle_svc.c

static NSUserDefaults *settings(void) { return NSUserDefaults.standardUserDefaults; }
static void machine(char out[64]) {
    size_t n = 64; strlcpy(out, "?", 64); sysctlbyname("hw.machine", out, &n, NULL, 0);
}
NSString *app_device_line(void) {
    char hw[64]; machine(hw); NSDictionary *info = NSBundle.mainBundle.infoDictionary; NSProcessInfo *p = NSProcessInfo.processInfo;
    return [NSString stringWithFormat:@"%s %s, app %@ (%@), %s, iOS %@, GPU %@; "
            "memory: %.0f MB in use, %.0f MB left to the system's limit, %.0f MB in the device",
            dm_game.title, dm_game.version, info[@"CFBundleShortVersionString"], info[@"CFBundleVersion"], hw, p.operatingSystemVersionString,
                MTLCreateSystemDefaultDevice().name,
            dm_footprint() / 1048576.0, os_proc_available_memory() / 1048576.0, p.physicalMemory / 1048576.0];
}

// ---------- Log ----------
static NSString *document(NSString *name) { return [app_folder(NSDocumentDirectory) stringByAppendingPathComponent:name]; }
static void log_open(void) {
    int fd = open(document(@"boot.launch.txt").fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    dup2(fd, STDERR_FILENO); close(fd); logstamp_stderr();
}
static void log_keep(void) {
    rename(document(@"boot.txt").fileSystemRepresentation, document(@"boot.previous.txt").fileSystemRepresentation);
    rename(document(@"boot.launch.txt").fileSystemRepresentation, document(@"boot.txt").fileSystemRepresentation);
}

// ---------- The player's settings ----------
bool app_renders_native;
static int g_fps; static bool g_upscale;   // as last applied
static int frame_rate(void) {   // held at 30 in Low Power Mode and when hot, as iOS slows the phone down then anyway and 60 would come unevenly
    NSProcessInfo *p = NSProcessInfo.processInfo;
    return nvn_fps_policy([settings() integerForKey:@"dm.fps"] == 30 ? 30 : 60, p.lowPowerModeEnabled, (int)p.thermalState,
        [settings() boolForKey:@"dm.hot_hold"]);
}
static void set_size(const char *name, unsigned w, unsigned h) {
    char b[32]; if (w) snprintf(b, sizeof b, "%ux%u", w, h); else snprintf(b, sizeof b, "%u", h);
    setenv(name, b, 0);   // (env.txt's stays)
}
static void render_native(UIScreen *screen) {
    char hw[64]; machine(hw); unsigned w, h, other_w, other_h; CGSize px = screen.nativeBounds.size;
    if (!dm_native_size((unsigned)px.width, (unsigned)px.height, &w, &h)) return;
    app_renders_native = true; set_size("DM_RENDER_HEIGHT", 0, h);
    // The game makes its window textures once: for the larger of the device's two screens
    if (dm_native_other_screen(hw, &other_w, &other_h) && dm_native_size(other_w, other_h, &other_w, &other_h) && other_h > h) {
        w = other_w; h = other_h;
    }
    set_size("DM_DISPLAY_SIZE", w, h);
}
static void settings_at_start(UIScreen *screen) {
    NSInteger lines = [settings() integerForKey:@"dm.render_height"];
    g_fps = frame_rate(); g_upscale = [settings() boolForKey:@"dm.metalfx"];
    if (g_fps == 30) setenv("DM_FPS", "30", 0);
    if (g_upscale) setenv("DM_UPSCALE", "metalfx", 0);
    if (lines > 0) set_size("DM_RENDER_HEIGHT", 0, (unsigned)lines);
    if (lines < 0) render_native(screen);
    // This app's own language setting first
    const char *language = dm_lang_pick(NSLocale.preferredLanguages.firstObject.UTF8String, dm_game.languages);
    if (language) setenv("DM_LANG", language, 0);
}
static void settings_changed(void) {   // or the power mode, or the thermal state
    int fps = frame_rate(); bool upscale = [settings() boolForKey:@"dm.metalfx"];
    if (fps != g_fps) { g_fps = fps; mtl_fps_set(fps); front_ios_frame_rate(fps); LOG("app: %d fps", fps); }
    if (upscale != g_upscale) { g_upscale = upscale; mtl_upscale_set(upscale); }
}

// ---------- The game data: the player's own copy ----------
static NSString *first_existing(NSArray<NSString *> *paths) {
    for (NSString *p in paths) if ([NSFileManager.defaultManager fileExistsAtPath:p]) return p;
    return nil;
}
static NSString *support(NSString *name) { return [app_folder(NSApplicationSupportDirectory) stringByAppendingPathComponent:name]; }
static NSString *bundled(NSString *name) { return [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:name]; }
// ios/run.sh push-data; the Files app; an IPA with the data
static NSString *find_romfs(void) { return first_existing(@[support(@"romfs"), document(@"RomFS"), bundled(@"RomFS")]); }
static NSString *find_fonts(void) { return first_existing(@[support(@"sysfont"), document(@"sysfont"), bundled(@"sysfont")]); }
static void keep_out_of_backups(NSString *folder) {   // 2.7 GB, copied in again at will
    [[NSURL fileURLWithPath:folder] setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
}

// ---------- The host ----------
static bool g_running;
static void *host_main(void *own_save) {
    if (own_save) dm_cloud_boot();
    dm_main(1, (char *[]){"dmhost", NULL});
    return NULL;
}
static void set_folder(const char *name, NSString *path) {
    [NSFileManager.defaultManager createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:nil];
    setenv(name, path.fileSystemRepresentation, 0);
}
static void host_start(NSString *romfs, UIScreen *screen) {
    g_running = true;
    bool own_save = !getenv("DM_SAVE");   // (a test's save stays out of iCloud)
    NSString *fonts = find_fonts(), *caches = app_folder(NSCachesDirectory);
    settings_at_start(screen);
    set_folder("DM_SAVE", document(@"save")); set_folder("DM_TEMP", document(@"temp"));
    set_folder("DM_CACHE", [caches stringByAppendingPathComponent:@"cache_storage"]);
    setenv("DM_ROMFS", romfs.fileSystemRepresentation, 0); keep_out_of_backups(romfs);
    if (fonts) { setenv("DM_SYSFONT", fonts.fileSystemRepresentation, 0); keep_out_of_backups(fonts); }
    setenv("DM_PRODUCT", bundled(@"dm").fileSystemRepresentation, 0);
    setenv("DM_NVN_SHMAP", bundled(@"dm/shader_map.tsv").fileSystemRepresentation, 0);
    setenv("DM_MSL_DIR", bundled(@"msl").fileSystemRepresentation, 0);
    chdir(app_folder(NSDocumentDirectory).fileSystemRepresentation);   // relative paths in env.txt
    LOG("app: starting the host; RomFS %s, fonts %s", romfs.UTF8String, fonts.UTF8String ?: "none");
    [NSThread detachNewThreadWithBlock:^{ dm_host_load(); }];          // alongside the rest of the start
    front_ios_start(); front_ios_frame_rate(g_fps);
    for (NSNotificationName n in @[NSUserDefaultsDidChangeNotification, NSProcessInfoPowerStateDidChangeNotification,
        NSProcessInfoThermalStateDidChangeNotification])
        [NSNotificationCenter.defaultCenter addObserverForName:n object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *x) {
            (void)x; settings_changed(); }];
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64 << 20);
    pthread_t t; if (pthread_create(&t, &a, host_main, (void *)(uintptr_t)own_save)) die("cannot start the host's thread");
}

// ---------- Screens ----------
@interface DmGameController : UIViewController
@end
@implementation DmGameController
// A swipe from an edge first shows the home indicator, only a second one leaves the game. Not together with prefersHomeIndicatorAutoHidden, which
// takes precedence and brings the indicator back at every tap
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }
- (BOOL)prefersStatusBarHidden { return YES; }
@end

// A text instead of the game, with a button that goes on and one for the logs
@interface DmTextController : UIViewController
@end
@implementation DmTextController { NSString *_text, *_button; void (^_next)(void); }
- (instancetype)initWithText:(NSString *)text button:(NSString *)button next:(void (^)(void))next {
    self = [super init]; _text = [NSString stringWithFormat:@"%s %s\n\n%@", dm_game.title, dm_game.version, text]; _button = button; _next = next;
    return self;
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (void)viewDidLoad {
    [super viewDidLoad]; self.view.backgroundColor = UIColor.blackColor;
    UILabel *l = [UILabel new]; l.text = _text; l.numberOfLines = 0; l.textColor = UIColor.whiteColor; l.textAlignment = NSTextAlignmentCenter;
    l.font = [UIFont systemFontOfSize:15];
    __weak DmTextController *me = self; void (^next)(void) = _next;
    UIButton *go = [UIButton systemButtonWithPrimaryAction:[UIAction actionWithTitle:_button image:nil identifier:nil handler:^(UIAction *a) {
        (void)a; next(); }]];
    UIButton *logs = [UIButton systemButtonWithPrimaryAction:[UIAction actionWithTitle:@"Export Diagnostics" image:nil identifier:nil handler:^(UIAction *a) {
        (void)a; app_export_logs(me); }]];
    UIStackView *buttons = [[UIStackView alloc] initWithArrangedSubviews:@[go, logs]]; buttons.spacing = 40;
    UIStackView *all = [[UIStackView alloc] initWithArrangedSubviews:@[l, buttons]]; all.axis = UILayoutConstraintAxisVertical;
    all.alignment = UIStackViewAlignmentCenter; all.spacing = 24;
    all.translatesAutoresizingMaskIntoConstraints = NO; [self.view addSubview:all]; UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[[all.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [all.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
        [all.widthAnchor constraintLessThanOrEqualToAnchor:safe.widthAnchor constant:-40]]];
}
@end

static bool gpu_supported(void) {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
#if TARGET_OS_SIMULATOR
    return d != nil;   // no real GPU family: for the controls and the lifecycle, not the picture
#elif DM_NVN_M3
    return [d supportsFamily:MTLGPUFamilyMetal3];
#else
    return [d supportsFamily:MTLGPUFamilyMetal4];
#endif
}

@interface SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow *window;
@end
@implementation SceneDelegate { NSString *_romfs; }
- (void)say:(NSString *)text button:(NSString *)button {
    __weak SceneDelegate *me = self;
    self.window.rootViewController = [[DmTextController alloc] initWithText:text button:button next:^{ [me open]; }];
}
- (void)open {
    char why[1024] = "no RomFS folder"; NSString *romfs = find_romfs();
    if (!gpu_supported()) {
        [self say:@"This device's GPU does not support the Metal version this build needs (Metal 4: A14 or M1 and newer)." button:@"Retry"]; return;
    }
    if (!romfs || !dm_romfs_validate(romfs.fileSystemRepresentation, why, sizeof why)) {
        LOG("app: the game data is missing: %s", why);
        [self say:[NSString stringWithFormat:@"The game data is missing or incomplete:\n%s\n\nCopy the RomFS of your own copy of the game into the folder "
                   "\"RomFS\" of this app (Files app → On My iPhone), and the console's shared fonts into \"sysfont\". Then tap Retry.", why] button:@"Retry"];
        return;
    }
    _romfs = romfs;
    DmGameController *c = [DmGameController new]; c.view = front_ios_view(self.window.windowScene.screen); app_overlay_attach(c.view);
    self.window.rootViewController = c;
    // After Retry: in front already; else sceneWillEnterForeground starts it
    UISceneActivationState now = self.window.windowScene.activationState;
    if (now == UISceneActivationStateForegroundActive || now == UISceneActivationStateForegroundInactive) [self start];
}
- (void)start {
    if (g_running || !_romfs) return;
    host_start(_romfs, self.window.windowScene.screen); front_ios_event(SCENE_RETURNS);
    if (self.window.windowScene.activationState == UISceneActivationStateForegroundActive) front_ios_event(SCENE_ACTIVE);
}
// The home screen icon's action (project.yml)
static BOOL is_export(UIApplicationShortcutItem *item) { return [item.type isEqualToString:@"export-diagnostics"]; }
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
    (void)session;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene]; self.window.backgroundColor = UIColor.blackColor;
    if (is_export(options.shortcutItem)) [self say:@"The logs of the last sessions can be shared before the game starts." button:@"Start the Game"];
    else [self open];
    [self.window makeKeyAndVisible];
}
- (void)windowScene:(UIWindowScene *)scene performActionForShortcutItem:(UIApplicationShortcutItem *)item completionHandler:(void (^)(BOOL))done {
    (void)scene; if (is_export(item)) app_export_logs(self.window.rootViewController);
    done(is_export(item));
}
- (void)sceneWillEnterForeground:(UIScene *)s {
    (void)s; static dispatch_once_t once; dispatch_once(&once, ^{ log_keep(); });
    if (g_running) front_ios_event(SCENE_RETURNS); else [self start];
}
- (void)sceneDidBecomeActive:(UIScene *)s { (void)s; if (g_running) { settings_changed(); front_ios_event(SCENE_ACTIVE); } }
- (void)sceneWillResignActive:(UIScene *)s { (void)s; if (g_running) front_ios_event(SCENE_RESIGNS); }
- (void)sceneDidEnterBackground:(UIScene *)s { (void)s; if (g_running) front_ios_event(SCENE_LEAVES); }
- (void)sceneDidDisconnect:(UIScene *)s { (void)s; if (g_running) dm_host_shutdown("the scene is gone"); }
@end

@interface App : UIResponder <UIApplicationDelegate>
@end
@implementation App
- (void)applicationWillTerminate:(UIApplication *)a { (void)a; if (g_running) dm_host_shutdown("the app is ending"); }
- (void)applicationDidReceiveMemoryWarning:(UIApplication *)a {   // the only sign before iOS ends the app for its memory
    (void)a;
    LOG("[red] app: memory warning: %.0f MB in use, %.0f MB left, GPU %llu MB", dm_footprint() / 1048576.0, os_proc_available_memory() / 1048576.0,
        g_running ? mtl_gpu_allocated_mb() : 0);
}
@end

static void from_env_file(const char *name, const char *value, void *ctx) {
    (void)ctx; setenv(name, value, 1); LOG("app: env.txt: %s=%s", name, value);
}
int main(int argc, char *argv[]) {
    @autoreleasepool {
        log_open();
        dm_env_file_each(bundled(@"dm/env.txt").fileSystemRepresentation, from_env_file, NULL);
        dm_env_file_each(document(@"env.txt").fileSystemRepresentation, from_env_file, NULL);
        svc_reserve_early();   // the guest's address space, while the largest gap is free: before UIKit and Metal take theirs
        struct rlimit files = {4096, 4096}; getrlimit(RLIMIT_NOFILE, &files);   // the system's 256 is what the game keeps open
        files.rlim_cur = MIN(files.rlim_max, 4096); setrlimit(RLIMIT_NOFILE, &files);
        [settings() registerDefaults:@{@"dm.fps": @60, @"dm.hot_hold": @YES, @"dm.icloud": @YES, @"dm.log_overlay_lines": @14}];
        LOG("app: %s", app_device_line().UTF8String);
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(App.class));
    }
}
