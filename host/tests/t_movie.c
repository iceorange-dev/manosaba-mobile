// link: t_movie_clip.m host/media/movie_av.m host/runtime/hstack.S host/runtime/hstack.c
// The movie library (hle/hle_movie.c with media/movie_av.m), called as Unity's VideoPlayer calls it: through the objects' vtables, each sample of the
// extractor copied into a decoder. t_movie_clip.m writes the clip: 12 one-colour frames at 24 a second and a 440 Hz tone, H.264 and AAC in an MP4.
#include "../hle/hle_movie.c"
#include <dirent.h>
#include <math.h>

struct dm_flags g_flag;
static dm_config g_config;
static char g_folder[600];
const dm_config *dm_cfg(void) { return &g_config; }
int dm_fs_host_file(const char *path, char *out, size_t n) { snprintf(out, n, "%s/%s", g_folder, strchr(path, '/') + 1); return !access(out, R_OK); }
static int g_event[3];   // the game's events are these: input, output, format
static void set_event(int *e) { ++*e; }
void *sdk_symbol(const char *name) { return strstr(name, "SignalEvent") ? (void *)set_event : (void *)free; }

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

enum { WIDTH = 320, HEIGHT = 240, RATE = 24, FRAMES = 12, KEY_EVERY = 6, TONE = 440, FRAME_SIZE = WIDTH * HEIGHT * 3 / 2 };
int t_movie_clip(const char *file, int w, int h, int fps, int nframes, int key_every, void (*ycbcr)(int frame, uint8_t out[3]), int tone_hz);
static void colour(int i, uint8_t c[3]) { c[0] = (uint8_t)(40 + 12 * i); c[1] = (uint8_t)(90 + 6 * i); c[2] = (uint8_t)(170 - 6 * i); }

// The game's ClientStreamReader
static int g_opened, g_closed;
static bool stream_open(reader *r, const char *path, void **handle) {
    char file[1024];
    (void)r;
    dm_fs_host_file(path, file, sizeof file);
    *handle = fopen(file, "rb");
    g_opened += *handle != NULL;
    return *handle;
}
static size_t stream_read(reader *r, void *handle, int64_t offset, void *out, size_t n) { (void)r; fseeko(handle, offset, SEEK_SET); return fread(out, 1, n, handle); }
static void stream_close(reader *r, void *handle) { (void)r; g_closed++; fclose(handle); }

// The slots Unity uses
enum { X_END, X_SET_FILE = 2, X_TRACKS = 4, X_DESCRIBE, X_SELECT, X_UNSELECT, X_SEEK, X_TRACK, X_READ, X_ADVANCE, X_TIME, X_SAMPLE, X_SET_READER = 15 };
enum { D_CONFIGURE = 2, D_EVENTS, D_FORMAT, D_START, D_FLUSH = 8, D_TAKE_INPUT, D_INPUT, D_SEND, D_TAKE_OUTPUT, D_OUTPUT, D_OUTPUT_SIZE, D_GIVE_OUTPUT };
#define CALL(object, slot, ...) (((movie_status (*)())(object).calls[slot])(&(object), ##__VA_ARGS__))
#pragma clang diagnostic ignored "-Wdeprecated-non-prototype"

typedef struct { int n, ended, wrong, in_order, silent; int64_t us[64]; int picture[64]; double power; long samples; } heard;
static int picture_of(const uint8_t *nv12) {   // -1: none of the clip's
    for (int i = 0; i < FRAMES; i++) {
        uint8_t c[3];
        colour(i, c);
        int worst = 0;
        for (int p = 0; p < FRAME_SIZE; p++) {
            int d = abs(nv12[p] - (p < WIDTH * HEIGHT ? c[0] : c[1 + p % 2]));
            if (d > worst) worst = d;
        }
        if (worst <= 4) return i;
    }
    return -1;
}
static void take_outputs(decoder_object *d, bool video, heard *h) {
    static uint8_t data[FRAME_SIZE];
    int32_t o, more;
    int64_t us;
    uint32_t flags;
    while (!CALL(*d, D_TAKE_OUTPUT, &o, &us, &flags, &more)) {
        movie_buffer b = {data, sizeof data, 0, 0};
        CHECK(!CALL(*d, D_OUTPUT, o, &b));
        h->ended |= flags & BUFFER_END_OF_STREAM;
        if (!h->ended) {
            h->us[h->n % 64] = us;
            if (video) h->picture[h->n % 64] = b.size == FRAME_SIZE ? picture_of(data) : -1;
            else for (int i = 0; i < b.size / 2; i += 2) { h->power += pow(((int16_t *)data)[i], 2); h->samples++; }
            h->n++;
        }
        CHECK(!CALL(*d, D_GIVE_OUTPUT, o));
    }
}
static void play(extractor_object *x, decoder_object *d, bool video, bool end, heard *h) {   // the selected track; then its end is told, or not (a loop)
    *h = (heard){0};
    int32_t i, more;
    int64_t us;
    while (!CALL(*x, X_TIME, &us)) {
        movie_buffer b;
        while (CALL(*d, D_TAKE_INPUT, &i, &more)) take_outputs(d, video, h);
        CHECK(!CALL(*d, D_INPUT, i, &b) && !CALL(*x, X_READ, &b) && !CALL(*d, D_SEND, i, 0, b.size, us, 0) && !CALL(*x, X_ADVANCE));
    }
    take_outputs(d, video, h);
    if (!end) return;
    CHECK(!CALL(*d, D_TAKE_INPUT, &i, &more) && !CALL(*d, D_SEND, i, 0, 0, (int64_t)0, BUFFER_END_OF_STREAM));
    for (int k = 0; k < 8; k++) take_outputs(d, video, h);
}
static movie_status make_decoder(decoder_object *d, int type, media_data **track, void **events) {
    decoder_new(d, type);
    CALL(*d, D_EVENTS, events);
    return CALL(*d, D_CONFIGURE, track);
}
static int copies(void) {
    int n = 0;
    DIR *d = opendir(g_folder);
    for (struct dirent *e; (e = readdir(d));) n += !strncmp(e->d_name, "movie-", 6);
    closedir(d);
    return n;
}
static int32_t number(media_data **d, const char *key) { int32_t v = -1; find_int32(d, key, &v); return v; }

static void videos(extractor_object *x, int track, media_data **format) {
    void *events[3] = {NULL};   // registered empty, filled in later
    decoder_object d;
    heard h;
    int32_t size, alignment;
    CHECK(make_decoder(&d, DECODE_AAC, format, events) == MOVIE_UNSUPPORTED_MEDIA && make_decoder(&d, DECODE_H264, format, events) == MOVIE_OK);
    for (int i = 0; i < 3; i++) events[i] = &g_event[i];
    CHECK(!CALL(d, D_OUTPUT_SIZE, &size, &alignment) && size == FRAME_SIZE && !CALL(d, D_START) && g_event[EVENT_INPUT] && g_event[EVENT_FORMAT] == 1);
    media_data *out = NULL;
    int32_t l, t, r, b;
    CHECK(!CALL(d, D_FORMAT, &out) && number(&out, "stride") == WIDTH && number(&out, "nv12-uv-offset") == WIDTH * HEIGHT);
    CHECK(find_rect(&out, "crop", &l, &t, &r, &b) && l == 0 && t == 0 && r == WIDTH - 1 && b == HEIGHT - 1 && !find_rect(format, "crop", &l, &t, &r, &b));
    CALL(*x, X_SELECT, track);
    play(x, &d, true, false, &h);   // the game loops: it goes back and feeds on without telling the end
    CHECK(h.n == FRAMES && !h.ended && g_event[EVENT_OUTPUT] >= 1);
    for (int i = 0; i < FRAMES; i++) CHECK(h.picture[i] == i && llabs(h.us[i] - i * 1000000 / RATE) <= 1);
    CALL(*x, X_SEEK, (int64_t)0);
    play(x, &d, true, true, &h);
    CHECK(h.n == FRAMES && h.ended);
    for (int i = 0; i < FRAMES; i++) CHECK(h.picture[i] == i);
    CALL(*x, X_SEEK, (int64_t)0);
    int32_t i, more;
    for (int k = 0; k < SLOTS; k++) CHECK(!CALL(d, D_TAKE_INPUT, &i, &more) && more == SLOTS - 1 - k);
    CHECK(CALL(d, D_TAKE_INPUT, &i, &more) == MOVIE_NO_INPUT && !CALL(d, D_FLUSH) && !CALL(d, D_TAKE_INPUT, &i, &more));
    CALL(*x, X_UNSELECT, track);
    decoder_end(&d);
    data_delete(&out);
}
static void sound(extractor_object *x, int track, media_data **format) {
    void *events[3] = {&g_event[0], &g_event[1], &g_event[2]};
    decoder_object d;
    heard h;
    CHECK(make_decoder(&d, DECODE_AAC, format, events) == MOVIE_OK && !CALL(d, D_START));
    CALL(*x, X_SELECT, track);
    play(x, &d, false, true, &h);
    CHECK(h.ended && labs(h.samples - 24000) <= 2048 && fabs(sqrt(h.power / (double)h.samples) - 11585) < 1159);   // half a second at half scale
    decoder_end(&d);
}

int main(void) {
    snprintf(g_folder, sizeof g_folder, "%s/t_movie.XXXXXX", getenv("TMPDIR"));
    if (!mkdtemp(g_folder)) return 1;
    g_config.temp = g_folder;
    char file[700], junk[700];
    snprintf(file, sizeof file, "%s/clip.mp4", g_folder);
    snprintf(junk, sizeof junk, "%s/junk.mp4", g_folder);
    if (!t_movie_clip(file, WIDTH, HEIGHT, RATE, FRAMES, KEY_EVERY, colour, TONE)) return 1;
    FILE *f = fopen(junk, "wb");
    fputs("not a movie", f);
    fclose(f);

    struct { void *destructors[2]; void *calls[3]; } calls = {{NULL}, {(void *)stream_open, (void *)stream_read, (void *)stream_close}};
    reader stream = {(void *)&calls};
    extractor_object x, again, in_place;
    int32_t tracks = 0;
    extractor_new(&x);
    extractor_new(&again);
    extractor_new(&in_place);
    CHECK(CALL(x, X_SET_READER, &stream, "content:/none.mp4") == MOVIE_UNSUPPORTED_MEDIA && CALL(x, X_SET_READER, &stream, "content:/junk.mp4") == MOVIE_UNSUPPORTED_MEDIA && !copies());
    CHECK(!CALL(x, X_SET_READER, &stream, "content:/clip.mp4") && !CALL(again, X_SET_READER, &stream, "content:/clip.mp4") && copies() == 1 && g_opened == 2 && g_closed == 2);
    CHECK(CALL(in_place, X_SET_FILE, "content:/none.mp4") == MOVIE_UNSUPPORTED_MEDIA && !CALL(x, X_TRACKS, &tracks) && tracks == 2);
    media_data *format[2] = {NULL};
    const char *mime = "";
    for (int i = 0; i < 2; i++) CHECK(!CALL(x, X_DESCRIBE, i, &format[i]));
    int video = find_string(&format[0], "mime", &mime) && !strcmp(mime, "video/avc") ? 0 : 1, audio = 1 - video;
    int64_t us = 0;
    CHECK(number(&format[video], "width") == WIDTH && number(&format[video], "height") == HEIGHT && number(&format[video], "frame-rate") == RATE);
    CHECK(find_int64(&format[video], "durationUs", &us) && llabs(us - 500000) <= 1000000 / RATE && number(&format[audio], "channel-count") == 2 && number(&format[audio], "sample-rate") == 48000);
    media_data *sample = NULL;
    CALL(x, X_SELECT, video);
    CHECK(!CALL(x, X_SAMPLE, &sample) && number(&sample, "is-sync-frame") == 1 && !CALL(x, X_ADVANCE) && !CALL(x, X_SAMPLE, &sample) && number(&sample, "is-sync-frame") == 0);
    CALL(x, X_SEEK, (int64_t)300000);
    CHECK(!CALL(x, X_SAMPLE, &sample) && number(&sample, "is-sync-frame") == 1 && !CALL(x, X_TIME, &us) && us <= 300000);
    CALL(x, X_UNSELECT, video);
    videos(&x, video, &format[video]);
    sound(&x, audio, &format[audio]);
    CALL(x, X_END);
    CHECK(copies() == 1);
    CALL(again, X_END);
    CHECK(copies() == 0);
    unlink(file);
    unlink(junk);
    rmdir(g_folder);
    printf("t_movie: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
