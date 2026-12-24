// link: host/runtime/romfs_validate.c
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../game.h"
#include "../romfs_validate.h"
#include "check.h"
static const dm_game_file g_files[] = {{"Data/a.bin", 4}, {"Data/sub/b.bin", 2}};
const dm_game_profile dm_game = {.romfs_files = g_files, .romfs_nfiles = 2, .romfs_tree = "Data", .romfs_tree_files = 3, .romfs_tree_bytes = 9};
static char g_root[600];
static void put(const char *name, const char *text) {
    char p[1024]; snprintf(p, sizeof p, "%s/%s", g_root, name); FILE *f = fopen(p, "w"); fputs(text, f); fclose(f);
}
static bool valid(char why[256]) { return dm_romfs_validate(g_root, why, 256); }
int main(void) {
    char why[256], p[1024]; snprintf(g_root, sizeof g_root, "%s/t_romfs.XXXXXX", getenv("TMPDIR")); mkdtemp(g_root);
    CHECK(!valid(why) && !strcmp(why, "missing Data/a.bin"), "%s", why);
    snprintf(p, sizeof p, "%s/Data", g_root); mkdir(p, 0755); strcat(p, "/sub"); mkdir(p, 0755);
    put("Data/a.bin", "abcd"); put("Data/sub/b.bin", "xy"); put("Data/sub/c.bin", "123");
    CHECK(valid(why) && strstr(why, "complete"), "%s", why);
    put("Data/.DS_Store", "finder"); CHECK(valid(why), "names with a dot are not counted: %s", why);
    put("Data/a.bin", "abc"); CHECK(!valid(why) && strstr(why, "is 3 bytes, should be 4"), "%s", why);
    put("Data/a.bin", "abcd"); put("Data/sub/c.bin", "12");
    CHECK(!valid(why) && strstr(why, "3 files, 8 bytes; should be 3 files, 9 bytes"), "%s", why);
    return checked();
}
