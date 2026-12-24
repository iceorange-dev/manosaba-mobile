// link: host/cloud/cloudsync.c
// cloudsync.c with folders for devices (A, B, C) and for the cloud. What each side should have comes from the rules at its top.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "../cloud.h"
#include "check.h"
static const char *const PATTERNS[] = {"Saves/Game*.sav", "Saves/Global.sav"};
static char g_root[400], g_path[1024];
static const char *at(const char *device, const char *rest) { snprintf(g_path, sizeof g_path, "%s/%s%s", g_root, device, rest); return g_path; }
static void put(const char *device, const char *name, const char *text, long written) {
    char rest[200]; snprintf(rest, sizeof rest, ".save/Saves/%s", name); mkdir(at(device, ".save"), 0755); mkdir(at(device, ".save/Saves"), 0755);
    FILE *f = fopen(at(device, rest), "w"); fputs(text, f); fclose(f); utimes(g_path, (struct timeval[]){{written, 0}, {written, 0}});
}
static const char *get(const char *device, const char *name) {
    static char text[64]; char rest[200]; snprintf(rest, sizeof rest, ".save/Saves/%s", name);
    FILE *f = fopen(at(device, rest), "r"); if (!f) return "";
    text[fread(text, 1, sizeof text - 1, f)] = 0; fclose(f); return text;
}
static void gone(const char *device, const char *name) {
    char rest[200]; snprintf(rest, sizeof rest, ".save/Saves/%s", name); unlink(at(device, rest));
}
static int backups(const char *device, const char *start) {
    DIR *d = opendir(at(device, ".bak")); int n = 0;
    for (struct dirent *e; d && (e = readdir(d));) n += !strncmp(e->d_name, start, strlen(start));
    if (d) closedir(d);
    return n;
}
static bool in_cloud(const char *pack) { char rest[200]; snprintf(rest, sizeof rest, "/%s", pack); return !access(at("cloud", rest), F_OK); }
static bool is(const char *a, const char *b) { return !strcmp(a, b); }
static bool g_ready = true; static bool ready(const char *pack) { (void)pack; return g_ready; }
enum when { RUNNING, LAUNCH };
static int sync_(const char *device, enum when when) {
    char save[500], cloud[500], bak[500], state[500]; strcpy(save, at(device, ".save")); strcpy(cloud, at("cloud", ""));
    strcpy(bak, at(device, ".bak")); strcpy(state, at(device, ".state"));
    return dm_cloud_sync(save, cloud, bak, state, PATTERNS, 2, when == LAUNCH, 5000000, ready);
}
int main(void) {
    snprintf(g_root, sizeof g_root, "%s/t_cloudsync.XXXXXX", getenv("TMPDIR")); mkdtemp(g_root); mkdir(at("cloud", ""), 0755);
    mkdir(at("B", ".save"), 0755); mkdir(at("C", ".save"), 0755); struct stat st;

    put("A", "Game1.sav", "a1", 1000); put("A", "Global.sav", "g1", 1000); put("A", "Settings.json", "s", 1000);
    CHECK(sync_("A", LAUNCH) == 2 && in_cloud("Saves%2FGame1.sav.pack") && !in_cloud("Saves%2FSettings.json.pack"), "the matching files go up");
    g_ready = false; CHECK(!sync_("B", LAUNCH), "a pack not downloaded yet is left alone"); g_ready = true;
    CHECK(sync_("B", LAUNCH) == 2 && is(get("B", "Game1.sav"), "a1") && !stat(at("B", ".save/Saves/Game1.sav"), &st) && st.st_mtime == 1000,
        "and down, with their times");
    CHECK(!sync_("A", LAUNCH) && !sync_("B", LAUNCH), "nothing more to do");

    put("A", "Game1.sav", "a2", 2000);
    CHECK(sync_("A", RUNNING) == 1 && !sync_("B", RUNNING) && is(get("B", "Game1.sav"), "a1"), "a running game's save is not touched");
    CHECK(sync_("B", LAUNCH) == 1 && is(get("B", "Game1.sav"), "a2") && backups("B", "Saves%2FGame1.sav-1000") == 1,
        "at launch it is, the old copy backed up");

    put("A", "Game1.sav", "a3", 3000); put("B", "Game1.sav", "b3", 3500);
    CHECK(sync_("A", RUNNING) == 1 && sync_("B", LAUNCH) == 1 && is(get("B", "Game1.sav"), "b3") && backups("B", "Saves%2FGame1.sav-3000") == 1,
        "both changed: the newer wins, the other is backed up");
    CHECK(sync_("A", LAUNCH) == 1 && is(get("A", "Game1.sav"), "b3"), "on both");

    put("C", "Global.sav", "own", 9000);
    CHECK(!sync_("C", RUNNING) && is(get("C", "Global.sav"), "own"), "a first sync waits for the launch");
    CHECK(sync_("C", LAUNCH) == 2 && is(get("C", "Global.sav"), "g1") && backups("C", "Saves%2FGlobal.sav-9000") == 1,
        "and takes the cloud's, though older");

    put("A", "Game2.sav", "x", 4000); sync_("A", RUNNING); sync_("B", LAUNCH); gone("A", "Game2.sav");
    CHECK(sync_("A", RUNNING) == 1 && sync_("B", LAUNCH) == 1 && is(get("B", "Game2.sav"), "") && backups("B", "Saves%2FGame2.sav-") == 1,
        "deleted while running: on every device, backed up");
    CHECK(!sync_("C", LAUNCH) && !sync_("B", LAUNCH), "a deletion is not news twice");
    gone("B", "Global.sav"); CHECK(sync_("B", LAUNCH) == 1 && is(get("B", "Global.sav"), "g1"), "missing at launch: fetched back");
    put("B", "Game2.sav", "again", 6000);
    CHECK(sync_("B", RUNNING) == 1 && sync_("A", LAUNCH) == 1 && is(get("A", "Game2.sav"), "again"), "made again after a deletion");

    for (int i = 0; i < 5; i++) {
        char v[8]; snprintf(v, sizeof v, "v%d", i); put("A", "Game3.sav", v, 7000 + i); sync_("A", RUNNING); sync_("B", LAUNCH);
    }
    CHECK(is(get("B", "Game3.sav"), "v4") && backups("B", "Saves%2FGame3.sav-") == 3 && !backups("B", "Saves%2FGame3.sav-7000"),
        "the newest 3 backups stay");

    put("A", "Game%5.sav", "percent", 8000);
    CHECK(sync_("A", RUNNING) == 1 && in_cloud("Saves%2FGame%255.sav.pack") && sync_("B", LAUNCH) == 1 && is(get("B", "Game%5.sav"), "percent"),
        "%% in a name");
    char from[500]; strcpy(from, at("cloud", "/Saves%2FGame1.sav.pack")); link(from, at("cloud", "/Saves%2FGame4.sav.pack"));
    CHECK(!sync_("B", LAUNCH) && is(get("B", "Game4.sav"), ""), "a pack of another file is refused");
    CHECK(dm_cloud_pack_stamp(from) == 3500000 && dm_cloud_backup_pack(at("C", ".bak"), from, "Saves%2FGame1.sav.pack")
        && backups("C", "Saves%2FGame1.sav-3500000") == 1, "a conflict version into the backup");
    return checked();
}
