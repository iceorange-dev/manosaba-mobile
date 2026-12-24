#include "romfs_validate.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "game.h"

typedef struct { int files; long long bytes; } tally;
static void count(const char *dir, tally *t) {   // names starting with a dot (.DS_Store) left out
    DIR *d = opendir(dir); if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        char path[4096]; struct stat st; snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (e->d_name[0] == '.' || stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) count(path, t); else { t->files++; t->bytes += st.st_size; }
    }
    closedir(d);
}
bool dm_romfs_validate(const char *dir, char *why, size_t why_n) {
    char path[4096]; struct stat st; tally t = {0};
    for (int i = 0; i < dm_game.romfs_nfiles; i++) {
        const dm_game_file *f = &dm_game.romfs_files[i]; snprintf(path, sizeof path, "%s/%s", dir, f->path);
        if (stat(path, &st)) { snprintf(why, why_n, "missing %s", f->path); return false; }
        if (st.st_size != f->size) {
            snprintf(why, why_n, "%s is %lld bytes, should be %lld (not fully copied, or another version)", f->path, (long long)st.st_size, f->size);
            return false;
        }
    }
    snprintf(path, sizeof path, "%s/%s", dir, dm_game.romfs_tree); count(path, &t);
    bool whole = t.files == dm_game.romfs_tree_files && t.bytes == dm_game.romfs_tree_bytes;
    snprintf(why, why_n, "%s has %d files, %lld bytes%s", dm_game.romfs_tree, t.files, t.bytes, whole ? ": complete" : "");
    if (!whole) {
        size_t n = strlen(why);
        snprintf(why + n, why_n - n, "; should be %d files, %lld bytes (not fully copied)", dm_game.romfs_tree_files, dm_game.romfs_tree_bytes);
    }
    return whole;
}
