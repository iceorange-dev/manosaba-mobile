// link: host/game/game.c host/gen/manosaba/game_profile.c host/runtime/plat_apple.c
// nn::fs (hle/hle_fs.c) on a real folder, with failing writes and clones: the save as a transaction, a full disk among them, then names, files, folders.
#include <stdbool.h>
#include <sys/types.h>
#include <unistd.h>
static ssize_t test_pwrite(int fd, const void *p, size_t n, off_t at);
static int test_clone(const char *from, const char *to);
#include "../plat.h"
#define pwrite test_pwrite
#define dm_clone_tree test_clone
#include "../hle/hle_fs.c"
#undef pwrite
#undef dm_clone_tree

struct dm_flags g_flag;
static dm_config g_config;
const dm_config *dm_cfg(void) { return &g_config; }
void dm_guest_write_prepare(void *p, size_t n) { (void)p; (void)n; }
static int g_told;   // the errno the player was told of
void front_save_failed(int error) { g_told = error; }
static int g_short, g_full, g_no_clone;   // the next write writes 3 bytes; the next one 0; so many clones fail
static ssize_t test_pwrite(int fd, const void *p, size_t n, off_t at) {
    if (g_full) { g_full = 0; return 0; }
    if (g_short) { g_short = 0; n = 3; }
    return pwrite(fd, p, n, at);
}
static int test_clone(const char *from, const char *to) {
    if (!g_no_clone) return dm_clone_tree(from, to);
    g_no_clone--;
    errno = ENOSPC;
    return -1;
}

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
static Result put(const char *path, const char *text) {
    uint64_t f;
    file_create(path, 0);
    Result r = file_open(&f, path, OPEN_WRITE | OPEN_APPEND);
    if (r) return r;
    r = file_write(f, 0, text, strlen(text));
    file_close(f);
    return r;
}
static bool holds(const char *host_file, const char *text) {   // text NULL: there is no such file
    char got[64] = "";
    FILE *f = fopen(host_file, "rb");
    if (!f) return !text;
    fread(got, 1, sizeof got - 1, f);
    fclose(f);
    return text && !strcmp(got, text);
}
static bool reads(const char *path, const char *text) {
    char got[64] = "";
    uint64_t f;
    size_t n;
    if (file_open(&f, path, OPEN_READ)) return false;
    bool ok = !file_read(&n, f, 0, got, sizeof got - 1) && n == strlen(text) && !strcmp(got, text);
    file_close(f);
    return ok;
}
static void remount(void) { g_mounts = 0; CHECK(mount_rom("rom") == RES_OK && mount_save("save") == RES_OK); }

static void saves(void) {
    CHECK(!has_save() && make_save() == RES_OK && has_save() && has_save_of(dm_game.program_id) && !has_save_of(1));
    remount();
    g_short = 1;
    CHECK(put("save:/a", "first") == RES_OK && dm_fs_save_pending() && holds("save/a", NULL) && reads("save:/a", "first"));
    CHECK(commit("save") == RES_OK && !dm_fs_save_pending() && holds("save/a", "first"));
    put("save:/a", "SECOND");
    CHECK(mount_save("save") == RES_OK && reads("save:/a", "SECOND"));   // mounted already: nothing is thrown away
    remount();   // the program ended before it committed
    CHECK(reads("save:/a", "first"));
    g_full = 1;
    CHECK(put("save:/a", "third") == RES_FAIL && put("save:/b", "more") == RES_OK && commit("save") == RES_FAIL && g_told == ENOSPC);
    CHECK(holds("save/a", "first") && holds("save/b", NULL) && reads("save:/a", "first") && access("save.new", F_OK));
    g_full = 1;
    put("save:/a", "fourth");
    g_no_clone = 1;   // the copy cannot be made anew either: the next commit is refused too, the one after goes through
    CHECK(commit("save") == RES_FAIL && put("save:/c", "x") == RES_OK && commit("save") == RES_FAIL && holds("save/c", NULL));
    CHECK(put("save:/a", "fifth") == RES_OK && commit_all((const char *[]){"rom", "save"}, 2) == RES_OK && holds("save/a", "fifth"));
    g_no_clone = 1;
    put("save:/a", "sixth");
    CHECK(commit("save") == RES_FAIL && holds("save/a", "fifth") && commit("save") == RES_OK && holds("save/a", "sixth"));
    g_no_clone = 1;
    g_told = 0;
    remount();        // no room for the copy: the game can read and not write
    CHECK(g_told == ENOSPC && reads("save:/a", "sixth") && put("save:/a", "no") == RES_FAIL && commit("save") == RES_OK);
    CHECK(file_create("save:/a", 0) == RES_PATH_EXISTS && folder_create("save:/new") == RES_FAIL && file_delete("save:/a") == RES_FAIL && holds("save/a", "sixth"));
    CHECK(mount_save_read_only("ro", 1) == RES_TARGET_NOT_FOUND && mount_save_read_only("ro", dm_game.program_id) == RES_OK && reads("ro:/a", "sixth"));
    remount();
}

static int count(const char *path, int mode, int64_t *listed) {
    folder *f;
    folder_entry e[7];
    int64_t all = -1, n = 0;
    *listed = 0;
    if (folder_open(&f, path, mode)) return -1;
    folder_read(&n, e, f, 1);
    *listed += n;
    folder_count(&all, f);
    while (!folder_read(&n, e, f, 7) && n) *listed += n;
    folder_close(f);
    return (int)all;
}
static void names(void) {
    int32_t type;
    uint64_t f;
    int64_t n, listed;
    CHECK(reads("rom:/Data/x", "rom") && reads("/rom:/Data/x", "rom") && file_open(&f, "rom:/Data", OPEN_READ) == RES_PATH_NOT_FOUND);
    CHECK(file_open(&f, "rom:/Data/y", OPEN_READ) == RES_PATH_NOT_FOUND && file_open(&f, "rom:/Data/x/y", OPEN_READ) == RES_PATH_NOT_FOUND);
    CHECK(file_open(&f, "no:/x", OPEN_READ) == RES_PATH_NOT_FOUND && file_open(&f, "rom:/Data/x", OPEN_WRITE) == RES_FAIL);
    CHECK(is_mounted("rom") && !is_mounted("no") && path_is_mounted("rom:/a") && !path_is_mounted("no:/a") && !path_is_mounted(NULL));
    CHECK(folder_create("save:/d") == RES_OK && folder_create("save:/d") == RES_PATH_EXISTS && folder_create("save:/q/r") == RES_PATH_NOT_FOUND);
    CHECK(entry_type(&type, "save:/d") == RES_OK && type == ENTRY_FOLDER && entry_type(&type, "save:/a") == RES_OK && type == ENTRY_FILE);
    for (int i = 0; i < 20; i++) {
        char path[32];
        snprintf(path, sizeof path, "save:/d/%d", i);
        CHECK(put(path, "12345") == RES_OK);
    }
    CHECK(folder_create("save:/d/e") == RES_OK && put("save:/d/e/f", "") == RES_OK);
    CHECK(count("save:/d", LIST_FILES, &listed) == 20 && listed == 20 && count("save:/d", LIST_FILES | LIST_FOLDERS, &listed) == 21 && listed == 21);
    CHECK(count("save:/d", LIST_FOLDERS, &listed) == 1 && count("save:/none", LIST_FILES, &listed) == -1);
    CHECK(entry_rename("save:/d/1", "save:/d/2") == RES_PATH_EXISTS && entry_rename("save:/d/1", "save:/d/e/1") == RES_OK && reads("save:/d/e/1", "12345"));
    CHECK(folder_delete("save:/d/e") == RES_FAIL && folder_empty("save:/d") == RES_OK && count("save:/d", LIST_FILES | LIST_FOLDERS, &listed) == 0);
    CHECK(folder_delete("save:/d") == RES_OK && file_delete("save:/d") == RES_PATH_NOT_FOUND && folder_create("save:/d") == RES_OK && folder_delete_all("save:/d") == RES_OK);
    char byte[2];
    size_t got = 9;
    CHECK(file_open(&f, "save:/a", OPEN_READ | OPEN_WRITE) == RES_OK && file_mode(f) == (OPEN_READ | OPEN_WRITE) && file_set_size(f, 1) == RES_OK);
    CHECK(file_size(&n, f) == RES_OK && n == 1 && file_read_all(f, 0, byte, 1) == RES_OK && file_read_all(f, 0, byte, 2) == RES_FAIL);
    file_close(f);
    CHECK(file_read(&got, 0, 0, byte, 1) == RES_FAIL && got == 0 && file_write(0, 0, byte, 1) == RES_FAIL && free_space(&n, "save:/") == RES_OK && n > 0);
    CHECK(mount_ram_disk("ram") == RES_OK && put("ram:/x", "1") == RES_OK && mount_ram_disk("ram") == RES_OK && file_delete("ram:/x") == RES_PATH_NOT_FOUND);
}

int main(void) {
    char folder[1024];
    snprintf(folder, sizeof folder, "%s/t_fs.XXXXXX", getenv("TMPDIR"));
    if (!mkdtemp(folder) || chdir(folder) || mkdir("rom", 0755) || mkdir("rom/Data", 0755)) return 1;
    FILE *f = fopen("rom/Data/x", "wb");
    fputs("rom", f);
    fclose(f);
    g_config = (dm_config){.romfs = "rom", .save = "save/", .temp = "temp"};
    saves();
    names();
    chdir("/");
    remove_tree(folder);
    printf("t_fs: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
