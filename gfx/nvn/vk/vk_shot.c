// Screenshots of presented pictures as PNGs: DM_NVN_SHOT=<present>[,<present>...]:<path> (%d in the path: the present) and the command channel's shot.
#include "vk.h"
#include "../../../host/config.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <zlib.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_path[1024]; static uint64_t g_due, g_presents;   // the picture asked for; an empty path: none

void dm_gfx_shot_at(long k, const char *path) {
    pthread_mutex_lock(&g_mu); g_due = g_presents + (uint64_t)(k > 1 ? k : 1); snprintf(g_path, sizeof g_path, "%s", path); pthread_mutex_unlock(&g_mu);
}
static bool chunk(FILE *f, const char *type, const void *d, uint32_t n) {
    uint32_t length = htonl(n), sum = htonl((uint32_t)crc32(crc32(0, (const uint8_t *)type, 4), d, n));
    return fwrite(&length, 4, 1, f) && fwrite(type, 4, 1, f) && fwrite(d, 1, n, f) == n && fwrite(&sum, 4, 1, f);
}
static bool png_write(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    // (each row's first byte: no filter)
    size_t line = 3 * (size_t)w + 1; uLongf n = compressBound(line * h); uint8_t *rows = calloc(line, h), *packed = malloc(n);
    for (size_t i = 0; rows && i < (size_t)w * h; i++) memcpy(rows + i / w * line + 1 + 3 * (i % w), rgba + 4 * i, 3);
    FILE *f = rows && packed && compress2(packed, &n, rows, line * h, 6) == Z_OK ? fopen(path, "wb") : NULL;
    const struct __attribute__((packed)) { uint32_t w, h; uint8_t depth, type, rest[3]; } head = {htonl(w), htonl(h), 8, 2, {0}};
    bool ok = f && fwrite("\x89PNG\r\n\x1a\n", 8, 1, f) && chunk(f, "IHDR", &head, sizeof head) && chunk(f, "IDAT", packed, (uint32_t)n) && chunk(f, "IEND", "", 0);
    if (f && fclose(f)) ok = false;
    free(rows); free(packed); return ok;
}
static void shot(const tex_t *t, const int crop[4], const char *path) {
    const vk_img *im = vk_tex_drawn(t); bool ok = false;
    if (im && (im->fmt == VK_FORMAT_R8G8B8A8_UNORM || im->fmt == VK_FORMAT_R8G8B8A8_SRGB)) {
        uint32_t w = crop[2] > 0 ? (uint32_t)crop[2] : im->w, h = crop[3] > 0 ? (uint32_t)crop[3] : im->h;
        vk_hostbuf px = vk_host_buffer((VkDeviceSize)w * h * 4);
        VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {crop[0], crop[1], 0}, {w, h, 1}};
        vkCmdCopyImageToBuffer(vk_now_begin(), im->img, VK_IMAGE_LAYOUT_GENERAL, px.buf, 1, &r); vk_now_end();
        ok = png_write(path, px.cpu, w, h); vk_host_buffer_free(&px);
    }
    VLOG("%sscreenshot of present %llu: %s", ok ? "" : "[red] no ", (unsigned long long)g_presents, path);
}
static bool listed(const char *list, const char *colon) {   // the present is one of DM_NVN_SHOT's
    for (const char *p = list; p && p < colon; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) if (strtoull(p, NULL, 10) == g_presents) return true;
    return false;
}
void vk_shot_present(const tex_t *t, const int crop[4]) {
    char path[1024] = ""; const char *list = dm_cfg()->shots, *colon = list ? strchr(list, ':') : NULL;
    pthread_mutex_lock(&g_mu); if (++g_presents >= g_due) { memcpy(path, g_path, sizeof path); *g_path = 0; } pthread_mutex_unlock(&g_mu);
    if (*path) shot(t, crop, path);
    if (!colon || !listed(list, colon)) return;
    const char *name = colon + 1, *number = strstr(name, "%d");
    if (number) snprintf(path, sizeof path, "%.*s%llu%s", (int)(number - name), name, (unsigned long long)g_presents, number + 2);
    else snprintf(path, sizeof path, "%s", name);
    shot(t, crop, path);
}
