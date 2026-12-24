// iCloud save sync on iOS: finds the app's iCloud container, has its packs downloaded, and runs cloudsync.c over them.
// At launch, before the save is mounted, for at most 5 s: newer copies from the cloud go into the save. While the game runs only uploads: each commit
// of the save leaves a snapshot (a clone, nearly free), and the newest goes up within 30 s, or at once in the background.
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <Network/Network.h>
#import <UIKit/UIKit.h>
#include <stdatomic.h>
#include <sys/clonefile.h>
#include "cloud.h"
#include "config.h"
#include "dm.h"
#include "game.h"

extern void (*g_dm_save_commit_hook)(const char *commit_dir);   // hle_fs.c
static const double UPLOAD_DELAY_S = 30, LAUNCH_LIMIT_S = 5;
static NSString *g_cloud, *g_backup, *g_state, *g_snapshots;
static dispatch_queue_t g_queue;             // everything after the launch runs here
static NSString *g_pending;                  // the newest snapshot not uploaded yet
static _Atomic bool g_background;

static NSFileManager *files(void) { return NSFileManager.defaultManager; }
static NSURL *pack_url(NSString *name) { return [NSURL fileURLWithPath:[g_cloud stringByAppendingPathComponent:name]]; }
static NSArray<NSString *> *packs(void) {
    return [[files() contentsOfDirectoryAtPath:g_cloud error:nil]
        filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"SELF ENDSWITH '.pack'"]] ?: @[];
}
static bool downloaded(const char *pack) {
    NSString *status = nil;
    [pack_url(@(pack)) getResourceValue:&status forKey:NSURLUbiquitousItemDownloadingStatusKey error:nil];
    return !status || [status isEqualToString:NSURLUbiquitousItemDownloadingStatusCurrent];   // (none: a pack made here just now, or no such pack)
}
static bool all_downloaded(void) {
    for (NSString *p in packs()) if (!downloaded(p.UTF8String)) return false;
    return true;
}

// Two devices wrote the same pack: iCloud keeps one as current and the others as conflict versions. The one the game wrote last becomes current, the
// others go to the backup; if one cannot, all stay for the next launch
static void settle_conflicts(void) {
    for (NSString *name in packs()) {
        NSURL *url = pack_url(name); NSArray<NSFileVersion *> *versions = [NSFileVersion unresolvedConflictVersionsOfItemAtURL:url];
        if (!versions.count) continue;
        NSFileVersion *newest = nil; uint64_t best = dm_cloud_pack_stamp(url.fileSystemRepresentation); bool ok = true;
        for (NSFileVersion *v in versions) {
            uint64_t t = dm_cloud_pack_stamp(v.URL.fileSystemRepresentation); if (t > best) { best = t; newest = v; }
        }
        for (NSFileVersion *v in versions) if (v != newest) ok = ok
            && dm_cloud_backup_pack(g_backup.fileSystemRepresentation, v.URL.fileSystemRepresentation, name.UTF8String);
        if (newest) ok = ok && dm_cloud_backup_pack(g_backup.fileSystemRepresentation, url.fileSystemRepresentation, name.UTF8String)
            && [newest replaceItemAtURL:url options:0 error:nil];
        LOG("%siCloud sync: %s: %lu conflict versions %s", ok ? "" : "[red] ", name.UTF8String, (unsigned long)versions.count, ok ? "settled"
            : "could not be settled, kept");
        if (!ok) continue;
        for (NSFileVersion *v in versions) v.resolved = YES;
        [NSFileVersion removeOtherVersionsOfItemAtURL:url error:nil];
    }
}
static void run_sync(NSString *save, bool at_launch) {   // coordinated, so that no file the iCloud daemon is writing is read
    NSError *error = nil;
    [[NSFileCoordinator new] coordinateWritingItemAtURL:[NSURL fileURLWithPath:g_cloud]
        options:NSFileCoordinatorWritingForMerging error:&error byAccessor:^(NSURL *url) {
        if (at_launch) settle_conflicts();
        dm_cloud_sync(save.fileSystemRepresentation, url.fileSystemRepresentation, g_backup.fileSystemRepresentation, g_state.fileSystemRepresentation,
                      dm_game.save_sync, dm_game.save_sync_n, at_launch, (uint64_t)(NSDate.date.timeIntervalSince1970 * 1000), downloaded);
    }];
    if (error) LOG("[red] iCloud sync: %s", error.localizedDescription.UTF8String);
}
static bool turned_on(void) { return [NSUserDefaults.standardUserDefaults boolForKey:@"dm.icloud"]; }   // (on unless turned off: ios/Sources/main.m)

// ---------- While the game runs ----------
static void upload_pending(void) {
    NSString *snapshot = g_pending; g_pending = nil;
    if (!snapshot) return;
    if (turned_on()) run_sync(snapshot, false);
    [files() removeItemAtPath:snapshot error:nil];
}
static void on_commit(const char *committed) {   // under the save's lock
    static unsigned n; NSString *snapshot = [g_snapshots stringByAppendingPathComponent:[NSString stringWithFormat:@"%u", ++n]];
    if (clonefile(committed, snapshot.fileSystemRepresentation, 0)) {
        LOG("[red] iCloud sync: no snapshot of this save (%s): it goes up with the next one", strerror(errno)); return;
    }
    dispatch_async(g_queue, ^{ if (g_pending) [files() removeItemAtPath:g_pending error:nil]; g_pending = snapshot; });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, atomic_load(&g_background) ? 0 : (int64_t)(UPLOAD_DELAY_S * NSEC_PER_SEC)), g_queue,
        ^{ upload_pending(); });
}
void dm_cloud_background(void) {
    atomic_store(&g_background, true);
    if (!g_queue) return;
    UIApplication *app = UIApplication.sharedApplication; __block UIBackgroundTaskIdentifier task = UIBackgroundTaskInvalid;
    void (^end)(void) = ^{ if (task != UIBackgroundTaskInvalid) [app endBackgroundTask:task]; task = UIBackgroundTaskInvalid; };
    task = [app beginBackgroundTaskWithName:@"save upload" expirationHandler:end];
    dispatch_async(g_queue, ^{ upload_pending(); dispatch_async(dispatch_get_main_queue(), end); });
}
void dm_cloud_foreground(void) { atomic_store(&g_background, false); }

// ---------- At launch ----------
static bool wait_until(dispatch_semaphore_t done, CFAbsoluteTime end) {
    return !dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(fmax(end - CFAbsoluteTimeGetCurrent(), 0) * NSEC_PER_SEC)));
}
static bool network_up(CFAbsoluteTime end) {
    __block bool up = false; dispatch_semaphore_t done = dispatch_semaphore_create(0); nw_path_monitor_t m = nw_path_monitor_create();
    nw_path_monitor_set_queue(m, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
    nw_path_monitor_set_update_handler(m, ^(nw_path_t path) {
        up = nw_path_get_status(path) == nw_path_status_satisfied; dispatch_semaphore_signal(done); });
    nw_path_monitor_start(m); wait_until(done, end); nw_path_monitor_cancel(m);
    return up;
}
// A device that never synced: until the system has listed the cloud's files, the folder looks empty, and this device's save would go up over the
// cloud's. So it syncs once every listed pack is here; with none listed, only with the network up (the first device of all)
static bool first_sync_safe(CFAbsoluteTime end) {
    __block NSUInteger listed = 0, here = 0; __block NSMetadataQuery *query; __block id observer;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{
        query = [NSMetadataQuery new]; query.searchScopes = @[NSMetadataQueryUbiquitousDocumentsScope];
        query.predicate = [NSPredicate predicateWithFormat:@"%K LIKE '*.pack'", NSMetadataItemFSNameKey];
        observer = [NSNotificationCenter.defaultCenter addObserverForName:NSMetadataQueryDidFinishGatheringNotification object:query queue:nil
                                                               usingBlock:^(NSNotification *n) {
            (void)n; listed = query.resultCount;
            for (NSMetadataItem *pack in query.results) here += [files() fileExistsAtPath:((NSURL *)[pack valueForAttribute:NSMetadataItemURLKey]).path];
            dispatch_semaphore_signal(done);
        }];
        [query startQuery];
    });
    bool gathered = wait_until(done, end), safe = gathered && here == listed && (listed || network_up(CFAbsoluteTimeGetCurrent() + 1));
    dispatch_async(dispatch_get_main_queue(), ^{ [query stopQuery]; [NSNotificationCenter.defaultCenter removeObserver:observer]; });
    LOG("iCloud sync: the first on this device: %lu of the %lu packs listed are here%s", (unsigned long)here, (unsigned long)listed, safe ? ""
        : ": put off to the next launch");
    return safe;
}
void dm_cloud_boot(void) {   // not on the main thread: the listing runs there
    // An iOS app on a Mac is a developer's test, with the developer's own cloud
    if (!turned_on() || NSProcessInfo.processInfo.isiOSAppOnMac) return;
    const CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + LAUNCH_LIMIT_S; NSString *save = @(dm_cfg()->save);
    __block NSURL *container = nil; dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0),
        ^{ container = [files() URLForUbiquityContainerIdentifier:nil]; dispatch_semaphore_signal(done); });
    if (!wait_until(done, end) || !container) { LOG("iCloud sync: no iCloud for this app: the save stays on this device"); return; }
    g_cloud = [container.path stringByAppendingPathComponent:@"Documents/saves"];
    g_backup = [save stringByAppendingString:@".cloudbak"]; g_state = [save stringByAppendingString:@".cloudstate"];
    if (![files() attributesOfItemAtPath:g_state error:nil].fileSize && !first_sync_safe(end)) return;
    g_snapshots = [NSTemporaryDirectory() stringByAppendingPathComponent:@"cloudsnap"];
    [files() removeItemAtPath:g_snapshots error:nil];   // (a killed run's)
    for (NSString *dir in @[g_cloud, g_snapshots]) [files() createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    for (NSString *p in packs()) if (!downloaded(p.UTF8String)) [files() startDownloadingUbiquitousItemAtURL:pack_url(p) error:nil];
    while (!all_downloaded() && CFAbsoluteTimeGetCurrent() < end) usleep(100000);
    run_sync(save, true);
    g_queue = dispatch_queue_create("dm.cloud", DISPATCH_QUEUE_SERIAL);
    g_dm_save_commit_hook = on_commit;
}
#endif
