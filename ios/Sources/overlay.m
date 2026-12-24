// Over the game, from the settings: the last lines of the log (dm.log_overlay, only the red ones with dm.log_overlay_red, dm.log_overlay_lines of them) and
// the frame rate line (dm.perf_line). Touches go through to the game.
#include "app.h"

static UILabel *g_log, *g_perf;
static UILabel *label(UIView *game, UIFont *font) {
    UILabel *l = [UILabel new]; l.font = font; l.textColor = UIColor.whiteColor; l.backgroundColor = [UIColor colorWithWhite:0 alpha:0.55];
    l.hidden = YES; l.numberOfLines = 0; l.translatesAutoresizingMaskIntoConstraints = NO; [game addSubview:l];
    [l.topAnchor constraintEqualToAnchor:game.safeAreaLayoutGuide.topAnchor constant:4].active = YES;
    return l;
}
static NSArray<NSString *> *last_lines(NSUInteger count, BOOL red) {
    enum { TAIL = 32768, STAMP = 27, COLUMNS = 200 };   // STAMP: the time before each line (host/logstamp.h)
    NSFileHandle *f = [NSFileHandle fileHandleForReadingAtPath:app_log_file()]; NSMutableArray<NSString *> *lines = [NSMutableArray array];
    unsigned long long end = 0; [f seekToEndReturningOffset:&end error:nil]; [f seekToOffset:end > TAIL ? end - TAIL : 0 error:nil];
    NSData *tail = [f readDataToEndOfFileAndReturnError:nil] ?: NSData.data;
    NSUInteger cut = [tail rangeOfData:[NSData dataWithBytes:"\n" length:1] options:0 range:NSMakeRange(0, tail.length)].location;
    if (cut == NSNotFound) return lines;
    NSString *text = [[NSString alloc] initWithData:[tail subdataWithRange:NSMakeRange(cut, tail.length - cut)] encoding:NSUTF8StringEncoding];
    for (NSString *l in [text componentsSeparatedByString:@"\n"].reverseObjectEnumerator) {
        if (lines.count == count) break;
        if (l.length <= STAMP || (red && ![l containsString:@"[red] "])) continue;
        [lines insertObject:[l substringWithRange:NSMakeRange(STAMP, MIN(l.length - STAMP, COLUMNS))] atIndex:0];
    }
    return lines;
}
static NSAttributedString *coloured(NSArray<NSString *> *lines) {
    NSMutableAttributedString *all = [NSMutableAttributedString new];
    for (NSString *l in lines) {
        UIColor *c = [l containsString:@"[red] "] ? [UIColor colorWithRed:1 green:0.45 blue:0.45 alpha:1] : UIColor.whiteColor;
        [all appendAttributedString:[[NSAttributedString alloc] initWithString:[l stringByAppendingString:@"\n"]
            attributes:@{NSForegroundColorAttributeName: c}]];
    }
    return all;
}
static void refresh(void) {
    NSUserDefaults *d = NSUserDefaults.standardUserDefaults;
    g_log.hidden = ![d boolForKey:@"dm.log_overlay"]; g_perf.hidden = ![d boolForKey:@"dm.perf_line"];
    if (!g_log.hidden)
        g_log.attributedText = coloured(last_lines((NSUInteger)[d integerForKey:@"dm.log_overlay_lines"], [d boolForKey:@"dm.log_overlay_red"]));
    if (!g_perf.hidden) { char b[128]; dm_perf_line(b, sizeof b); g_perf.text = @(b); }
}
void app_overlay_attach(UIView *game) {
    g_log = label(game, [UIFont monospacedSystemFontOfSize:9 weight:UIFontWeightRegular]);
    g_perf = label(game, [UIFont monospacedDigitSystemFontOfSize:11 weight:UIFontWeightMedium]);
    [g_log.leadingAnchor constraintEqualToAnchor:game.safeAreaLayoutGuide.leadingAnchor constant:4].active = YES;
    [g_log.trailingAnchor constraintLessThanOrEqualToAnchor:game.safeAreaLayoutGuide.trailingAnchor constant:-4].active = YES;
    [g_perf.trailingAnchor constraintEqualToAnchor:game.safeAreaLayoutGuide.trailingAnchor constant:-4].active = YES;
    static NSTimer *timer; [timer invalidate];
    timer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *t) { (void)t; refresh(); }];
}
