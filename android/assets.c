// What the APK carries, copied out: the product (the loader maps files) and, in an APK made with the game's data (make apk-data), the RomFS and fonts.
// Each file goes through <file>.part, so a copy cut short is made again.
#include "app.h"
#include "dm.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sys/stat.h>
#include <unistd.h>

static bool write_all(int fd, const char *p, int n) {
    while (n > 0) { ssize_t k = write(fd, p, (size_t)n); if (k <= 0) return false; p += k; n -= (int)k; }
    return true;
}
static bool copy_out(AAssetManager *am, const char *asset, const char *dst, void (*copied)(size_t n)) {
    static char buf[1 << 20]; char part[1100]; snprintf(part, sizeof part, "%s.part", dst);
    AAsset *a = AAssetManager_open(am, asset, AASSET_MODE_STREAMING); int n = -1, fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    while (a && fd >= 0 && (n = AAsset_read(a, buf, sizeof buf)) > 0 && write_all(fd, buf, n)) if (copied) copied((size_t)n);
    if (a) AAsset_close(a);
    if (fd >= 0 && (fsync(fd) | close(fd))) n = -1;
    if (!n && !rename(part, dst)) return true;
    LOG("[red] app: %s could not be copied out of the APK: %s", asset, strerror(errno)); unlink(part); return false;
}

bool assets_product_out(AAssetManager *am, const char *apk, const char *dir) {
    char stamp[700], want[800], have[800] = "", src[300], dst[1000]; struct stat st;
    if (stat(apk, &st)) return false;
    snprintf(want, sizeof want, "%s %lld %lld", apk, (long long)st.st_size, (long long)st.st_mtim.tv_sec);
    mkdir(dir, 0700); snprintf(stamp, sizeof stamp, "%s/.from_apk", dir);
    FILE *f = fopen(stamp, "r"); if (f) { if (!fgets(have, sizeof have, f)) *have = 0; fclose(f); }
    if (!strcmp(want, have)) return true;
    unlink(stamp);
    AAssetDir *d = AAssetManager_openDir(am, "product"); bool ok = true; const char *name;
    while (ok && (name = AAssetDir_getNextFileName(d))) {
        snprintf(src, sizeof src, "product/%s", name); snprintf(dst, sizeof dst, "%s/%s", dir, name); ok = copy_out(am, src, dst, NULL);
    }
    AAssetDir_close(d);
    if (ok && (f = fopen(stamp, "w"))) { fputs(want, f); fclose(f); }
    return ok;
}

// ---------- The game's data: assets/<name>/ and its index assets/<name>.idx, "size<TAB>path" a line ----------
static char *index_text(AAssetManager *am, const char *name) {   // NULL: the APK carries none
    char path[64]; snprintf(path, sizeof path, "%s.idx", name);
    AAsset *a = AAssetManager_open(am, path, AASSET_MODE_BUFFER); if (!a) return NULL;
    size_t n = (size_t)AAsset_getLength(a); char *text = calloc(1, n + 1);
    if (text && AAsset_read(a, text, n) != (int)n) *text = 0;
    AAsset_close(a); return text;
}
typedef struct { char *rest; uint64_t size; char dst[1000]; const char *path; } missing;   // a file dir does not hold with its size
static bool next_missing(missing *m, const char *dir) {
    for (char *line; (line = strsep(&m->rest, "\n"));) {
        int at = 0; struct stat st; if (sscanf(line, "%" SCNu64 "\t%n", &m->size, &at) != 1 || !at) continue;
        m->path = line + at; snprintf(m->dst, sizeof m->dst, "%s/%s", dir, m->path);
        if (stat(m->dst, &st) || (uint64_t)st.st_size != m->size) return true;
    }
    return false;
}
uint64_t assets_data_missing(AAssetManager *am, const char *name, const char *dir) {
    char *text = index_text(am, name); missing m = {.rest = text}; uint64_t n = 0;
    while (next_missing(&m, dir)) n += m.size;
    free(text); return n;
}
bool assets_data_out(AAssetManager *am, const char *name, const char *dir, void (*copied)(size_t n)) {
    char *text = index_text(am, name), asset[600]; missing m = {.rest = text}; bool ok = true;
    while (ok && next_missing(&m, dir)) {
        for (char *s = strchr(m.dst + 1, '/'); s; s = strchr(s + 1, '/')) { *s = 0; mkdir(m.dst, 0700); *s = '/'; }
        snprintf(asset, sizeof asset, "%s/%s", name, m.path); ok = copy_out(am, asset, m.dst, copied);
    }
    free(text); return ok;
}
