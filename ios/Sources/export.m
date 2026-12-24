// Export Diagnostics: one redacted text file with the device, the settings and the last part of this session's and the previous one's log, for the share
// sheet. Nothing is sent by itself.
#include "app.h"
#include "dmsh_chain.h"
#include "game.h"
#include "redact.h"

enum { TAIL = 4 << 20 };
static NSString *tail(NSString *path) {
    NSData *d = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil]; if (!d) return @"(none)\n";
    NSData *last = d.length > TAIL ? [d subdataWithRange:NSMakeRange(d.length - TAIL, TAIL)] : d;
    return [[NSString alloc] initWithData:last encoding:NSUTF8StringEncoding]
        ?: [[NSString alloc] initWithData:last encoding:NSISOLatin1StringEncoding];
}
static NSString *head(void) {
    static NSString *const thermal[] = {@"nominal", @"fair", @"serious", @"critical"}; NSProcessInfo *p = NSProcessInfo.processInfo;
    NSMutableString *h = [NSMutableString stringWithFormat:@"%@\nshader chain %s, exported %@, thermal state %@, low power mode %@\nsettings:",
        app_device_line(), DMSH_CHAIN, NSDate.date,
                          thermal[p.thermalState], p.lowPowerModeEnabled ? @"on" : @"off"];
    [p.environment enumerateKeysAndObjectsUsingBlock:^(NSString *name, NSString *value, BOOL *stop) {
        (void)stop; if ([name hasPrefix:@"DM_"] || [name hasPrefix:@"MTL_"]) [h appendFormat:@" %@=%@", name, value]; }];
    return h;
}
void app_export_logs(UIViewController *from) {
    if (from.presentedViewController) return;
    NSString *top = head(), *now = app_log_file(), *before = [app_folder(NSDocumentDirectory) stringByAppendingPathComponent:@"boot.previous.txt"];
    NSURL *file = [NSURL fileURLWithPath:[NSTemporaryDirectory()
        stringByAppendingPathComponent:[NSString stringWithFormat:@"%s-diagnostics.txt", dm_game.id]]];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString *all = dm_redacted([NSString stringWithFormat:@"%@\n\n===== this session =====\n%@\n===== the session before =====\n%@", top,
            tail(now), tail(before)]);
        BOOL written = [all writeToURL:file atomically:YES encoding:NSUTF8StringEncoding error:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!written) { LOG("[red] export: could not write the file"); return; }
            UIActivityViewController *share = [[UIActivityViewController alloc] initWithActivityItems:@[file] applicationActivities:nil];
            share.popoverPresentationController.sourceView = from.view;   // (an iPad wants a place for it)
            share.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(from.view.bounds), CGRectGetMidY(from.view.bounds), 1, 1);
            [from presentViewController:share animated:YES completion:nil];
        });
    });
}
