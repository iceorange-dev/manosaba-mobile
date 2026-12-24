// iCloud save sync: cloud.m (the container, iOS) over cloudsync.c (files between two folders).
#pragma once
#include <stdbool.h>
#include <stdint.h>
// Syncs the files of save that match pat with cloud, each as a pack. at_launch: the local save may change; else only uploads. ready(pack's file
// name): false leaves its file alone (not downloaded yet). now_ms: the time of a deletion. Returns the number of actions
int dm_cloud_sync(const char *save, const char *cloud, const char *bak, const char *statef, const char *const *pat, int npat,
                  bool at_launch, uint64_t now_ms, bool (*ready)(const char *pack));
uint64_t dm_cloud_pack_stamp(const char *pack);                       // when the game wrote it, 0: unreadable
// the save file in pack, whose name in the cloud is name, into the backup
bool dm_cloud_backup_pack(const char *bak, const char *pack, const char *name);

void dm_cloud_boot(void);          // newer cloud copies into the save, before the game mounts it; at most 5 s
void dm_cloud_background(void);    // uploads what is pending, and from here on each commit at once
void dm_cloud_foreground(void);
