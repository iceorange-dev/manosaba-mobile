// Screenshots of presented pictures as PNGs: DM_NVN_SHOT=<present>[,<present>...]:<path> (%d in the path: the present) and the command channel's shot.
#include "vk.h"
#include "../../../host/config.h"
#include <stdio.h>
#include <zlib.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_path[1024];    // the picture asked for; empty: none
static uint64_t g_due, g_presents;

void dm_gfx_shot_at(long k, const char *path) {
    pthread_mutex_lock(&g_mu);
    g_due = g_presents + (uint64_t)(k > 1 ? k : 1);
    snprintf(g_path, sizeof g_path, "%s", path);
    pthread_mutex_unlock(&g_mu);
}
static bool chunk(FILE *f, const char type[4], const uint8_t *d, uint32_t n) {
    uint32_t length = htonl(n), sum = htonl((uint32_t)crc32(crc32(0, (const uint8_t *)type, 4), d, n));
    return fwrite(&length, 4, 1, f) && fwrite(type, 4, 1, f) && fwrite(d, 1, n, f) == n && fwrite(&sum, 4, 1, f);
}
static bool png_write(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h, bool bgra) {
    size_t line = 3 * (size_t)w + 1;
    uLongf packed_n = compressBound(line * h);
    uint8_t *rows = malloc(line * h), *packed = malloc(packed_n);
    for (uint32_t y = 0; rows && y < h; y++) {
        uint8_t *d = rows + y * line;
        *d++ = 0;   // no filter
        for (const uint8_t *s = rgba + (size_t)y * w * 4, *end = s + (size_t)w * 4; s < end; s += 4, d += 3) {
            d[0] = s[bgra ? 2 : 0];
            d[1] = s[1];
            d[2] = s[bgra ? 0 : 2];
        }
    }
    bool ok = rows && packed && compress2(packed, &packed_n, rows, line * h, 6) == Z_OK;
    FILE *f = ok ? fopen(path, "wb") : NULL;
    struct __attribute__((packed)) { uint32_t w, h; uint8_t depth, type, rest[3]; } head = {htonl(w), htonl(h), 8, 2, {0}};
    ok = f && fwrite("\x89PNG\r\n\x1a\n", 8, 1, f) && chunk(f, "IHDR", (const uint8_t *)&head, sizeof head) && chunk(f, "IDAT", packed, (uint32_t)packed_n) && chunk(f, "IEND", rows, 0);
    if (f && fclose(f)) ok = false;
    free(rows);
    free(packed);
    return ok;
}
static void shot(const tex_t *t, const int crop[4], const char *path) {
    NVNcopyRegion r = {crop[0], crop[1], 0, crop[2] > 0 ? crop[2] : (int)t->d.width, crop[3] > 0 ? crop[3] : (int)t->d.height, 1};
    int f = t->d.format;
    bool bgra = f == NVN_FORMAT_BGRA8 || f == NVN_FORMAT_BGRA8_SRGB;
    size_t row = (size_t)r.width * 4;
    uint8_t *px = nvn_fmt_bpb(f, NULL, NULL) == 4 ? malloc(row * (size_t)r.height) : NULL;
    bool ok = px && mtl_read_texels(t, 0, 0, &r, px, row, 0) && png_write(path, px, (uint32_t)r.width, (uint32_t)r.height, bgra);
    VLOG("%sscreenshot of present %llu: %s", ok ? "" : "[red] no ", (unsigned long long)g_presents, path);
    free(px);
}
static bool listed(const char *list, const char *colon) {   // the present is one of DM_NVN_SHOT's
    for (const char *p = list; p && p < colon; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL)
        if (strtoull(p, NULL, 10) == g_presents) return true;
    return false;
}
void vk_shot_present(const tex_t *t, const int crop[4]) {
    char path[1024] = "";
    const char *list = dm_cfg()->shots, *colon = list ? strchr(list, ':') : NULL;
    pthread_mutex_lock(&g_mu);
    g_presents++;
    if (*g_path && g_due <= g_presents) {
        memcpy(path, g_path, sizeof path);
        *g_path = 0;
    }
    pthread_mutex_unlock(&g_mu);
    if (*path) shot(t, crop, path);
    if (!colon || !listed(list, colon)) return;
    const char *number = strstr(colon + 1, "%d");
    if (number) snprintf(path, sizeof path, "%.*s%llu%s", (int)(number - colon - 1), colon + 1, (unsigned long long)g_presents, number + 2);
    else snprintf(path, sizeof path, "%s", colon + 1);
    shot(t, crop, path);
}
// The command channel's Metal diagnostics (host/front/cmdchan.c)
void mtl_passdump_next(long n);
void mtl_texdump_next(const char *path);
void mtl_passdump_next(long n) { (void)n; }
void mtl_texdump_next(const char *path) { (void)path; }
