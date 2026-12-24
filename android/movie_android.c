// host/movie_av.h with the NDK's media API. A reader has an extractor of its own on one track; compressed, it gives the samples as stored; decoded, a
// codec's output in buffers. The extractor tells presentation times only, so they stand for the decoding times too.
#include "dm.h"
#include "movie_av.h"
#include <fcntl.h>
#include <math.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAX_TRACKS = 8, PLANAR = 19, SEMIPLANAR = 21 };   // the last two: MediaCodec's COLOR_FormatYUV420Planar, a decoder's choice, and SemiPlanar (NV12)
struct mav_media { _Atomic int refs; int n; mav_track track[MAX_TRACKS]; size_t source[MAX_TRACKS]; char file[1024]; };   // source: the extractor's numbers
struct mav_reader {
    mav_media *m; const mav_track *t; bool compressed, fed; int fd; AMediaExtractor *x; AMediaCodec *c; int64_t from_us;   // fed: the codec has every sample
    int32_t format, stride, rows;                        // how the decoder lays a picture out
    uint8_t *buf; size_t cap;
};

// ---------- Files and their tracks ----------
static AMediaExtractor *extractor(const char *file, int *fd) {
    struct stat st; AMediaExtractor *x = AMediaExtractor_new(); *fd = open(file, O_RDONLY | O_CLOEXEC);
    if (x && *fd >= 0 && !fstat(*fd, &st) && AMediaExtractor_setDataSourceFd(x, *fd, 0, st.st_size) == AMEDIA_OK) return x;
    LOG("[red] [movie] %s cannot be read", file);
    if (x) AMediaExtractor_delete(x);
    if (*fd >= 0) close(*fd);
    *fd = -1; return NULL;
}
static int32_t number(AMediaFormat *f, const char *key) { int32_t v = 0; AMediaFormat_getInt32(f, key, &v); return v; }
static const char *mime_of(AMediaFormat *f) {
    const char *mime = NULL; return f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime ? mime : "";
}
static bool describe(AMediaFormat *f, mav_track *t) {   // false: neither picture nor sound
    const char *mime = mime_of(f), *lang = NULL; bool video = !strncmp(mime, "video/", 6); float rate = 0;
    if (!video && strncmp(mime, "audio/", 6)) return false;
    if (video) t->mime = !strcmp(mime, "video/avc") ? "video/avc" : "video/unknown";
    else t->mime = !strcmp(mime, "audio/mp4a-latm") ? "audio/mp4a-latm" : "audio/unknown";
    t->kind = video ? MAV_VIDEO : MAV_AUDIO; t->width = number(f, AMEDIAFORMAT_KEY_WIDTH); t->height = number(f, AMEDIAFORMAT_KEY_HEIGHT);
    t->channels = number(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT); t->sample_rate = number(f, AMEDIAFORMAT_KEY_SAMPLE_RATE);
    t->bit_rate = number(f, AMEDIAFORMAT_KEY_BIT_RATE); t->max_sample = number(f, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE);
    t->frame_rate = number(f, AMEDIAFORMAT_KEY_FRAME_RATE);
    if (!t->frame_rate && AMediaFormat_getFloat(f, AMEDIAFORMAT_KEY_FRAME_RATE, &rate)) t->frame_rate = (int32_t)lroundf(rate);
    AMediaFormat_getInt64(f, AMEDIAFORMAT_KEY_DURATION, &t->duration_us);
    if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_LANGUAGE, &lang) && lang && strcmp(lang, "und")) strlcpy(t->lang, lang, sizeof t->lang);
    return true;
}
mav_media *mav_open(const char *file) {
    int fd; AMediaExtractor *x = extractor(file, &fd); if (!x) return NULL;
    mav_media *m = calloc(1, sizeof *m); if (!m) die("no memory for a movie");
    snprintf(m->file, sizeof m->file, "%s", file); atomic_store(&m->refs, 1);
    for (size_t i = 0; i < AMediaExtractor_getTrackCount(x) && m->n < MAX_TRACKS; i++) {
        AMediaFormat *f = AMediaExtractor_getTrackFormat(x, i); if (describe(f, &m->track[m->n])) m->source[m->n++] = i;
        AMediaFormat_delete(f);
    }
    AMediaExtractor_delete(x); close(fd);
    if (m->n) return m;
    free(m); return NULL;
}
void mav_retain(mav_media *m) { atomic_fetch_add(&m->refs, 1); }
void mav_release(mav_media *m) { if (m && atomic_fetch_sub(&m->refs, 1) == 1) free(m); }
int mav_track_count(const mav_media *m) { return m->n; }
const mav_track *mav_track_at(const mav_media *m, int i) { return i >= 0 && i < m->n ? &m->track[i] : NULL; }

// ---------- Readers ----------
void mav_reader_free(mav_reader *r) {
    if (!r) return;
    if (r->c) { AMediaCodec_stop(r->c); AMediaCodec_delete(r->c); }
    if (r->x) { AMediaExtractor_delete(r->x); close(r->fd); }
    mav_release(r->m); free(r->buf); free(r);
}
static bool start_decoder(mav_reader *r, size_t source) {
    AMediaFormat *f = AMediaExtractor_getTrackFormat(r->x, source); r->c = AMediaCodec_createDecoderByType(mime_of(f));
    if (r->t->kind == MAV_VIDEO) AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, SEMIPLANAR);
    bool ok = r->c && AMediaCodec_configure(r->c, f, NULL, NULL, 0) == AMEDIA_OK && AMediaCodec_start(r->c) == AMEDIA_OK;
    if (!ok) LOG("[red] [movie] %s: no decoder for %s", r->m->file, mime_of(f));
    AMediaFormat_delete(f); return ok;
}
mav_reader *mav_reader_new(mav_media *m, int track, int64_t start_us, int compressed) {
    if (track < 0 || track >= m->n) return NULL;
    mav_reader *r = calloc(1, sizeof *r); if (!r) die("no memory for a movie");
    mav_retain(m); r->m = m; r->t = &m->track[track]; r->compressed = compressed; r->from_us = start_us > 0 ? start_us : 0;
    bool ok = (r->x = extractor(m->file, &r->fd)) && AMediaExtractor_selectTrack(r->x, m->source[track]) == AMEDIA_OK;
    if (ok && r->from_us) AMediaExtractor_seekTo(r->x, r->from_us, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
    if (ok && (compressed || start_decoder(r, m->source[track]))) return r;
    mav_reader_free(r); return NULL;
}
static uint8_t *room(mav_reader *r, size_t n) {
    if (n > r->cap) { free(r->buf); r->cap = n; if (!(r->buf = malloc(n))) die("no memory for a movie's sample"); }
    return r->buf;
}
static void feed(mav_reader *r) {   // the codec's free input buffers get the next samples
    for (ssize_t i; !r->fed && (i = AMediaCodec_dequeueInputBuffer(r->c, 0)) >= 0;) {
        size_t cap; uint8_t *p = AMediaCodec_getInputBuffer(r->c, (size_t)i, &cap); ssize_t n = p ? AMediaExtractor_readSampleData(r->x, p, cap) : -1;
        r->fed = n < 0;
        if (r->fed) AMediaCodec_queueInputBuffer(r->c, (size_t)i, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
        else { AMediaCodec_queueInputBuffer(r->c, (size_t)i, 0, (size_t)n, (uint64_t)AMediaExtractor_getSampleTime(r->x), 0); AMediaExtractor_advance(r->x); }
    }
}
static void layout_changed(mav_reader *r) {
    AMediaFormat *f = AMediaCodec_getOutputFormat(r->c);
    r->format = number(f, AMEDIAFORMAT_KEY_COLOR_FORMAT); r->stride = number(f, AMEDIAFORMAT_KEY_STRIDE); r->rows = number(f, AMEDIAFORMAT_KEY_SLICE_HEIGHT);
    if (r->stride < r->t->width) r->stride = r->t->width;
    if (r->rows < r->t->height) r->rows = r->t->height;
    AMediaFormat_delete(f);
}
static bool take_picture(mav_reader *r, const uint8_t *p, size_t n, mav_sample *out) {   // to NV12 at the track's size
    size_t w = (size_t)r->t->width, h = (size_t)r->t->height, half_w = (w + 1) / 2, half_h = (h + 1) / 2;
    size_t stride = (size_t)r->stride, luma = stride * (size_t)r->rows;
    bool planar = r->format == PLANAR;   // Cb's rows are half as wide then, and Cr's begin at `second`
    size_t half = stride / 2, second = luma + half * (((size_t)r->rows + 1) / 2);
    size_t need = planar ? second + half * (half_h - 1) + half_w : luma + stride * (half_h - 1) + w;
    if ((!planar && r->format != SEMIPLANAR) || n < need) {
        LOG("[red] [movie] %s: a picture of format %#x, %zu bytes, cannot be read", r->m->file, (unsigned)r->format, n); return false;
    }
    uint8_t *y = room(r, w * (h + half_h)), *c = y + w * h; out->data = y; out->size = w * (h + half_h);
    for (size_t i = 0; i < h; i++) memcpy(y + i * w, p + i * stride, w);
    for (size_t i = 0; i < half_h && !planar; i++) memcpy(c + i * w, p + luma + i * stride, w);
    for (size_t i = 0; i < w * half_h && planar; i++) { size_t row = i / w, x = i % w / 2; c[i] = p[(i % w % 2 ? second : luma) + row * half + x]; }
    return true;
}
static bool take_sound(mav_reader *r, const uint8_t *p, size_t n, mav_sample *out) { out->data = memcpy(room(r, n), p, n); out->size = n; return true; }
static int next_decoded(mav_reader *r, mav_sample *out) {
    for (int waited_ms = 0; waited_ms < 5000;) {   // (longer is a stuck decoder)
        feed(r);
        AMediaCodecBufferInfo info; ssize_t i = AMediaCodec_dequeueOutputBuffer(r->c, &info, 10000);
        if (i == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) layout_changed(r);
        if (i == AMEDIACODEC_INFO_TRY_AGAIN_LATER) waited_ms += 10;
        if (i < 0) continue;
        size_t cap, n = (size_t)info.size; const uint8_t *p = AMediaCodec_getOutputBuffer(r->c, (size_t)i, &cap);
        bool wanted = p && n && info.presentationTimeUs >= r->from_us;
        bool ok = wanted && (r->t->kind == MAV_VIDEO ? take_picture : take_sound)(r, p + info.offset, n, out);
        AMediaCodec_releaseOutputBuffer(r->c, (size_t)i, false); out->pts_us = out->dts_us = info.presentationTimeUs; out->sync = 1;
        if (wanted) return ok ? 1 : -1;
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) return 0;
    }
    LOG("[red] [movie] %s: the decoder gave nothing for 5 s", r->m->file); return -1;
}
int mav_reader_next(mav_reader *r, mav_sample *out) {
    memset(out, 0, sizeof *out); if (!r->compressed) return next_decoded(r, out);
    ssize_t n = AMediaExtractor_getSampleSize(r->x); if (n < 0) return 0;
    out->data = room(r, (size_t)n + 1); out->size = (size_t)n; if (AMediaExtractor_readSampleData(r->x, r->buf, (size_t)n) != n) return -1;
    out->pts_us = out->dts_us = AMediaExtractor_getSampleTime(r->x); out->sync = (AMediaExtractor_getSampleFlags(r->x) & AMEDIAEXTRACTOR_SAMPLE_FLAG_SYNC) != 0;
    AMediaExtractor_advance(r->x); return 1;
}
