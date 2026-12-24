// Game controllers and vibration through Apple's frameworks, for the Mac and iOS.
// Controls: the system's buttons A / B / X / Y are the game's: it reports a controller with printed letters by the letter, so a Switch controller has A
// on the right as on the Switch. Several controllers play as one: buttons add up, each stick comes from the controller that pushes it furthest.
// Vibration: each controller's motors play the game's two bands; with no controller that can, an iPhone plays them as single pulses.
#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>
#include "dm_input.h"
#include "haptics_map.h"
#include "hle.h"

// ---------- Controls ----------
static uint64_t buttons_of(GCExtendedGamepad *g) {
    const struct { GCControllerButtonInput *input; uint64_t button; } map[] = {
        {g.buttonA, DM_BTN_A}, {g.buttonB, DM_BTN_B}, {g.buttonX, DM_BTN_X}, {g.buttonY, DM_BTN_Y},
        {g.leftShoulder, DM_BTN_L}, {g.rightShoulder, DM_BTN_R}, {g.leftTrigger, DM_BTN_ZL}, {g.rightTrigger, DM_BTN_ZR},
        {g.leftThumbstickButton, DM_BTN_LS}, {g.rightThumbstickButton, DM_BTN_RS}, {g.buttonMenu, DM_BTN_PLUS}, {g.buttonOptions, DM_BTN_MINUS},
        {g.dpad.left, DM_BTN_LEFT}, {g.dpad.up, DM_BTN_UP}, {g.dpad.right, DM_BTN_RIGHT}, {g.dpad.down, DM_BTN_DOWN}};
    uint64_t held = 0;
    for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].input.pressed) held |= map[i].button;
    return held;
}
typedef struct { float x, y; } stick;
static void furthest(stick *s, GCControllerDirectionPad *pad) {
    stick p = {pad.xAxis.value, pad.yAxis.value}; if (hypotf(p.x, p.y) > hypotf(s->x, s->y)) *s = p;
}
static int32_t axis(float v) { return (int32_t)lroundf(fminf(fmaxf(v, -1), 1) * DM_STICK_MAX); }
static void publish(void) {   // every controller as it is now
    uint64_t held = 0; stick l = {0}, r = {0};
    for (GCController *c in GCController.controllers) if (c.extendedGamepad) {
        held |= buttons_of(c.extendedGamepad); furthest(&l, c.extendedGamepad.leftThumbstick); furthest(&r, c.extendedGamepad.rightThumbstick);
    }
    dm_pad_set(held, axis(l.x), axis(l.y), axis(r.x), axis(r.y));
}
void dm_gamepad_release_all(void) { dm_pad_set(0, 0, 0, 0, 0); }

// ---------- Vibration, on g_queue ----------
static dispatch_queue_t g_queue;
static CHHapticEvent *event(CHHapticEventType type, float intensity, float sharpness, NSTimeInterval duration) {
    return [[CHHapticEvent alloc] initWithEventType:type parameters:@[
        [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:intensity],
        [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticSharpness value:sharpness]]
            relativeTime:0 duration:duration];
}
static id<CHHapticPatternPlayer> play(CHHapticEngine *engine, CHHapticEvent *e) {
    CHHapticPattern *p = [[CHHapticPattern alloc] initWithEvents:@[e] parameters:@[] error:nil];
    id<CHHapticPatternPlayer> player = p ? [engine createPlayerWithPattern:p error:nil] : nil;
    return [player startAtTime:CHHapticTimeImmediate error:nil] ? player : nil;
}

// One motor. GameController's engines take plain patterns only, so a new level is a new endless event, and the one before it stops
@interface DmMotor : NSObject
@end
@implementation DmMotor { CHHapticEngine *_engine; id<CHHapticPatternPlayer> _player; BOOL _running; int _intensity, _sharpness; }
- (instancetype)initWithEngine:(CHHapticEngine *)engine {
    self = [super init]; _engine = engine; engine.playsHapticsOnly = YES; engine.autoShutdownEnabled = NO;
    __weak DmMotor *me = self;
    void (^lost)(void) = ^{ dispatch_async(g_queue, ^{ [me lost]; }); };
    engine.stoppedHandler = ^(CHHapticEngineStoppedReason r) { (void)r; lost(); }; engine.resetHandler = lost;
    return self;
}
- (void)lost { _running = NO; _player = nil; _intensity = 0; }
- (void)playValue:(const float *)value {
    float intensity, sharpness; dm_haptic_level(value, &intensity, &sharpness);
    int in = (int)lrintf(intensity * 50), sh = (int)lrintf(sharpness * 10);   // steps small enough not to feel
    if (in == _intensity && (!in || sh == _sharpness)) return;
    _intensity = in; _sharpness = sh;
    id<CHHapticPatternPlayer> next = nil;
    if (in && (_running = _running || [_engine startAndReturnError:nil]))
        next = play(_engine, event(CHHapticEventTypeHapticContinuous, in / 50.f, sh / 10.f, GCHapticDurationInfinite));
    [_player stopAtTime:CHHapticTimeImmediate error:nil];
    _player = next;
}
@end
static NSMapTable<GCController *, NSArray<DmMotor *> *> *g_motors;   // the left and the right one, or a single one
static void add_motors(GCController *c) {
    GCDeviceHaptics *h = c.haptics; if (!h) return;
    BOOL two = [h.supportedLocalities containsObject:GCHapticsLocalityLeftHandle]
        && [h.supportedLocalities containsObject:GCHapticsLocalityRightHandle];
    NSMutableArray *motors = [NSMutableArray array];
    for (GCHapticsLocality l in two ? @[GCHapticsLocalityLeftHandle, GCHapticsLocalityRightHandle] : @[GCHapticsLocalityDefault]) {
        CHHapticEngine *e = [h createEngineWithLocality:l]; if (e) [motors addObject:[[DmMotor alloc] initWithEngine:e]];
    }
    if (motors.count) [g_motors setObject:motors forKey:c];
}

#if TARGET_OS_IPHONE
static void phone_pulse(float peak) {
    static CHHapticEngine *engine; static dm_pulse_lim limit; static uint64_t retry_at;
    uint64_t now = now_ns();
    dm_pulse_note(&limit, peak, now);
    float strength = dm_pulse_take(&limit, now);
    if (!(strength > 0) || NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) return;
    if (!engine) {   // made in focus only: iOS stops it in the background and refuses a start there
        if (dm_focus_now() != 1 || now < retry_at || !CHHapticEngine.capabilitiesForHardware.supportsHaptics) return;
        CHHapticEngine *e = [[CHHapticEngine alloc] initAndReturnError:nil];
        e.playsHapticsOnly = YES;   // with audio events allowed, a start stalls the game's sound for seconds
        if (![e startAndReturnError:nil]) { retry_at = now + 5000000000ull; return; }
        void (^lost)(void) = ^{ dispatch_async(g_queue, ^{ engine = nil; }); };
        e.stoppedHandler = ^(CHHapticEngineStoppedReason r) { (void)r; lost(); }; e.resetHandler = lost;
        engine = e;
    }
    play(engine, event(CHHapticEventTypeHapticTransient, dm_haptic_gain(strength), 0.4f, 0));
}
#else
static void phone_pulse(float peak) { (void)peak; }
#endif

static void tick(void) {
    float v[2][4]; dm_vibration_take(v);
    const int low = v[1][0] > v[0][0], high = v[1][2] > v[0][2];   // for a single motor: each band from the side that has it stronger
    const float both[4] = {v[low][0], v[low][1], v[high][2], v[high][3]};
    for (NSArray<DmMotor *> *motors in g_motors.objectEnumerator) for (NSUInteger i = 0; i < motors.count; i++)
        [motors[i] playValue:motors.count == 2 ? v[i] : both];
    if (!g_motors.count) phone_pulse(fmaxf(both[0], both[2]));
}

static void attach(GCController *c) {
    LOG("gamepad: %s", c.vendorName.UTF8String ?: "a controller");
    c.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad *g, GCControllerElement *e) { (void)g; (void)e; publish(); };
    dispatch_async(g_queue, ^{ add_motors(c); });
}
void dm_gamepad_start(void) {
    g_queue = dispatch_queue_create("dm.haptics", DISPATCH_QUEUE_SERIAL); g_motors = [NSMapTable strongToStrongObjectsMapTable];
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserverForName:GCControllerDidConnectNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
        attach(n.object); }];
    [nc addObserverForName:GCControllerDidDisconnectNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
        GCController *c = n.object; publish(); dispatch_async(g_queue, ^{ [g_motors removeObjectForKey:c]; }); }];
    for (GCController *c in GCController.controllers) attach(c);
    static dispatch_source_t timer; timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, g_queue);
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, 15 * NSEC_PER_MSEC, 2 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{ tick(); }); dispatch_resume(timer);
}
