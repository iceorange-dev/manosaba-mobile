// movie_android.c with two clips (android/Makefile): movie.mp4, 1 s of red (H.264, 320x240, 30 fps, a key frame every 10) with a 440 Hz sine (AAC, 48 kHz
// stereo); movie1080.mp4, 0.2 s of blue at 1920x1080, whose rows a decoder may pad. Colours in BT.601 video range
#include "movie_av.h"
#include "check.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

// The codecs answer through binder; an app's process has the threads for it, a test must ask for them
static void binder_threads(void) {
    void *lib = dlopen("libbinder_ndk.so", RTLD_NOW); void (*start)(void) = lib ? (void (*)(void))dlsym(lib, "ABinderProcess_startThreadPool") : NULL;
    if (start) start();
}
typedef struct { int samples, y, cb, cr, peak; size_t bytes; int64_t first_us; bool same_size, in_order, starts_on_key; } reading;
static reading read_all(mav_media *m, int track, int64_t from_us, bool compressed, int w, int h, int row) {   // the colour in the picture's middle, on this row
    reading r = {.same_size = true, .in_order = true}; mav_sample s; int64_t last = -1; mav_reader *rd = mav_reader_new(m, track, from_us, compressed);
    for (; rd && mav_reader_next(rd, &s) == 1; r.samples++, last = s.pts_us) {
        if (!r.samples) { r.first_us = s.pts_us; r.starts_on_key = s.sync; }
        r.in_order &= s.pts_us > last; r.bytes += s.size; r.same_size &= s.size == (size_t)(w * h * 3 / 2);
        if (w && !compressed) { const uint8_t *c = s.data + w * h + row / 2 * w + w / 2; r.y = s.data[row * w + w / 2]; r.cb = c[0]; r.cr = c[1]; }
        for (size_t i = 0; !w && i + 1 < s.size; i += 2) { int v = abs((int16_t)(s.data[i] | s.data[i + 1] << 8)); if (v > r.peak) r.peak = v; }
    }
    mav_reader_free(rd); return r;
}
static bool near(int a, int b) { return abs(a - b) <= 6; }
int main(void) {
    binder_threads(); mav_media *m = mav_open("movie.mp4");
    CHECK(m && mav_track_count(m) == 2, "two tracks"); if (!m) return done();
    int video = mav_track_at(m, 0)->kind == MAV_VIDEO ? 0 : 1; const mav_track *v = mav_track_at(m, video), *a = mav_track_at(m, !video);
    CHECK(!strcmp(v->mime, "video/avc") && v->width == 320 && v->height == 240 && v->frame_rate == 30 && llabs(v->duration_us - 1000000) < 100000,
        "the video track");
    CHECK(!strcmp(a->mime, "audio/mp4a-latm") && a->channels == 2 && a->sample_rate == 48000, "the audio track");
    reading r = read_all(m, video, 0, true, 320, 240, 0);
    CHECK(r.samples == 30 && r.starts_on_key && r.in_order, "compressed: %d samples in order from a key frame", r.samples);
    r = read_all(m, video, 0, false, 320, 240, 120); CHECK(r.samples == 30 && r.same_size, "decoded: %d frames of NV12", r.samples);
    CHECK(near(r.y, 81) && near(r.cb, 90) && near(r.cr, 240), "red (%d, %d, %d)", r.y, r.cb, r.cr);
    r = read_all(m, !video, 0, false, 0, 0, 0);
    CHECK(r.bytes > 176000 && r.bytes < 208000 && r.peak > 8000, "sound: 1 s of 16-bit stereo (%zu bytes, peak %d)", r.bytes, r.peak);
    r = read_all(m, video, 500000, false, 320, 240, 0); CHECK(r.first_us >= 500000 && r.first_us < 540000, "from 0.5 s: the first frame is there");
    mav_release(m); m = mav_open("movie1080.mp4"); if (!m) { CHECK(false, "movie1080.mp4"); return done(); }
    r = read_all(m, 0, 0, false, 1920, 1080, 1079);
    CHECK(r.samples == 6 && r.same_size && near(r.y, 41) && near(r.cb, 240) && near(r.cr, 110), "1920x1080: blue to the last row");
    mav_release(m); return done();
}
