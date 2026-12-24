// movie::, Nintendo's movie library in subsdk0, which Unity's VideoPlayer drives through the vtables of its Extractor and Decoder. Here the system's media
// framework reads and decodes the file (movie_av.h). Unity copies each compressed sample from the extractor into the decoder; the decoder does not look at
// it: it reads the same track decoded, and answers each input with the next unit of it (a video frame in NV12, the PCM of one AAC packet), so the game
// cannot run ahead of the outputs it has not given back. When the game loops a movie the decoder starts reading again at the time of the next input.
// Objects are the game's (vtable, pointer to the host's state); layouts and slot orders are those of subsdk0's own.
#include "hle_local.h"
#include "movie_av.h"
#include <sys/stat.h>
#include <unistd.h>

typedef enum {   // movie::Status
    MOVIE_OK = 0, MOVIE_BUFFER_TOO_SMALL = 0x1005, MOVIE_NOT_SUPPORTED = 0x1006, MOVIE_IO_ERROR = 0x1009, MOVIE_NO_OUTPUT = 0x100e, MOVIE_NO_INPUT = 0x1011,
    MOVIE_END_OF_STREAM = 0x2000, MOVIE_NOT_CONFIGURED = 0x2001, MOVIE_NO_TRACK = 0x3000, MOVIE_NO_SOURCE = 0x3003, MOVIE_UNSUPPORTED_MEDIA = 0x4000,
} movie_status;
enum { BUFFER_END_OF_STREAM = 4, DECODE_H264 = 1, DECODE_AAC = 4, DEFAULT_PRIORITY = 16, MAX_TRACKS = 8 };
static void delete_object(void *self) { ((void (*)(void *))sdk_symbol("_ZdlPv"))(self); }
static int thread_priority(void) { return DEFAULT_PRIORITY; }

// ---------- movie::Buffer ----------
typedef struct { uint8_t *data; uint64_t capacity; int32_t offset, size; } movie_buffer;
static void buffer_new(movie_buffer *b) { *b = (movie_buffer){0}; }
static void *buffer_data(const movie_buffer *b) { return b->data; }
static int buffer_offset(const movie_buffer *b) { return b->offset; }
static int buffer_size(const movie_buffer *b) { return b->size; }
static void buffer_set_range(movie_buffer *b, int offset, int size) { b->offset = offset; b->size = size; }
static void buffer_set(movie_buffer *b, void *data, uint64_t capacity) { *b = (movie_buffer){.data = data, .capacity = capacity}; }
static movie_status buffer_fill(movie_buffer *b, const void *data, size_t n) {
    if (n > b->capacity) { LOG("[red] movie: %zu bytes for a buffer of %llu", n, b->capacity); return MOVIE_BUFFER_TOO_SMALL; }
    memcpy(b->data, data, n);
    buffer_set_range(b, 0, (int)n);
    return MOVIE_OK;
}

// ---------- movie::MediaData: what a track, the output of a decoder or a sample is, asked for by key ----------
typedef enum { DATA_EMPTY, DATA_TRACK, DATA_OUTPUT, DATA_SAMPLE } data_kind;
typedef struct {
    data_kind kind;
    union {
        struct { mav_media *media; int index; } track;   // DATA_TRACK, DATA_OUTPUT
        bool is_key_frame;
    };
} media_data;   // the game's object holds a pointer to it, NULL while it is empty

static bool has_track(const media_data *d) { return d && (d->kind == DATA_TRACK || d->kind == DATA_OUTPUT); }
static const mav_track *track_of(const media_data *d) { return mav_track_at(d->track.media, d->track.index); }
static void data_set(media_data **self, media_data to) {
    if (has_track(&to)) mav_retain(to.track.media);
    if (has_track(*self)) mav_release((*self)->track.media);
    if (!*self) *self = calloc(1, sizeof **self);
    **self = to;
}
static void data_new(media_data **self) { *self = NULL; }
static void data_clear(media_data **self) { data_set(self, (media_data){.kind = DATA_EMPTY}); }
static void data_delete(media_data **self) { data_clear(self); free(*self); *self = NULL; }
static media_data **data_assign(media_data **self, media_data *const *from) { data_set(self, *from ? **from : (media_data){.kind = DATA_EMPTY}); return self; }
static void data_copy(media_data **self, media_data *const *from) { data_new(self); data_assign(self, from); }

static bool find_int32(media_data *const *self, const char *key, int32_t *out) {
    const media_data *d = *self;
    if (d && d->kind == DATA_SAMPLE && !strcmp(key, "is-sync-frame")) { *out = d->is_key_frame; return true; }
    if (!has_track(d)) return false;
    const mav_track *t = track_of(d);
    bool video = t->kind == MAV_VIDEO, frames = video && d->kind == DATA_OUTPUT;
    int32_t frame_bytes = t->width * t->height * 3 / 2;
    const struct { const char *key; bool there; int32_t value; } values[] = {
        {"width", video, t->width}, {"height", video, t->height}, {"frame-rate", video, t->frame_rate}, {"bit-rate", t->bit_rate > 0, t->bit_rate},
        {"channel-count", !video, t->channels}, {"sample-rate", !video, t->sample_rate},
        {"max-input-size", true, !video ? 64 << 10 : t->max_sample ? t->max_sample : frame_bytes},
        {"stride", frames, t->width}, {"slice-height", frames, t->height}, {"nv12-y-stride", frames, t->width}, {"nv12-y-offset", frames, 0},
        {"nv12-uv-offset", frames, t->width * t->height},
    };
    for (size_t i = 0; i < sizeof values / sizeof *values; i++)
        if (values[i].there && !strcmp(values[i].key, key)) { *out = values[i].value; return true; }
    return false;
}
static bool find_int64(media_data *const *self, const char *key, int64_t *out) {
    if (!has_track(*self) || strcmp(key, "durationUs")) return false;
    *out = track_of(*self)->duration_us;
    return true;
}
static bool find_string(media_data *const *self, const char *key, const char **out) {
    if (!has_track(*self)) return false;
    const mav_track *t = track_of(*self);
    if (!strcmp(key, "mime")) *out = t->mime;
    else if (!strcmp(key, "media-language") && t->kind == MAV_AUDIO && *t->lang) *out = t->lang;
    else return false;
    return true;
}
static bool find_rect(media_data *const *self, const char *key, int32_t *left, int32_t *top, int32_t *right, int32_t *bottom) {   // the last ones inside
    if (!has_track(*self) || (*self)->kind != DATA_OUTPUT || strcmp(key, "crop")) return false;
    *left = *top = 0;
    *right = track_of(*self)->width - 1;
    *bottom = track_of(*self)->height - 1;
    return true;
}

// ---------- Files: read through the game's ClientStreamReader into a temporary copy, which the extractors of one path share, or in place ----------
typedef struct source { struct source *next; char path[512], file[1024]; mav_media *media; int users; bool copied; } source;
static source *g_sources;
static pthread_mutex_t g_sources_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct reader {   // movie::ClientStreamReader
    struct {
        void *destructors[2];
        bool (*open)(struct reader *, const char *path, void **handle);
        size_t (*read_at)(struct reader *, void *handle, int64_t offset, void *out, size_t n);
        void (*close)(struct reader *, void *handle);
    } const *calls;
} reader;

static bool copy_through(reader *r, const char *path, const char *file) {
    enum { CHUNK = 4 << 20 };
    void *handle = NULL;
    if (!r->calls->open(r, path, &handle)) return false;
    FILE *f = fopen(file, "wb");
    uint8_t *chunk = malloc(CHUNK);
    int64_t done = 0;
    bool good = f;
    for (size_t n = CHUNK; good && n == CHUNK; done += (int64_t)n) {
        n = r->calls->read_at(r, handle, done, chunk, CHUNK);
        good = n <= CHUNK && fwrite(chunk, 1, n, f) == n;
    }
    free(chunk);
    r->calls->close(r, handle);
    return f && !fclose(f) && good && done > 0;
}
static bool find_file(source *s, reader *r) {
    if (!r) return dm_fs_host_file(s->path, s->file, sizeof s->file);
    static unsigned copies;
    mkdir(dm_cfg()->temp, 0755);
    snprintf(s->file, sizeof s->file, "%s/movie-%u.mp4", dm_cfg()->temp, copies++);
    s->copied = true;
    return copy_through(r, s->path, s->file);
}
static source *source_open(const char *path, reader *r) {   // (r NULL: the path names a file the game mounted)
    HOLD(&g_sources_lock);
    source *s = g_sources;
    while (s && strcmp(s->path, path)) s = s->next;
    if (s) { s->users++; return s; }
    s = calloc(1, sizeof *s);
    strlcpy(s->path, path, sizeof s->path);
    if (find_file(s, r)) s->media = mav_open(s->file);
    LOG("%smovie %s", s->media ? "" : "[red] cannot be played: ", path);
    if (s->media) {
        s->users = 1;
        s->next = g_sources;
        return g_sources = s;
    }
    if (s->copied) unlink(s->file);
    free(s);
    return NULL;
}
static void source_close(source *s) {
    HOLD(&g_sources_lock);
    if (--s->users) return;
    source **p = &g_sources;
    while (*p != s) p = &(*p)->next;
    *p = s->next;
    mav_release(s->media);
    if (s->copied) unlink(s->file);
    free(s);
}

// ---------- movie::Extractor ----------
typedef struct { bool selected, has_sample; mav_reader *reader; mav_sample sample; } extractor_track;   // sample: its next one, in decode order
typedef struct { pthread_mutex_t lock; source *source; int tracks; extractor_track track[MAX_TRACKS]; } extractor;
typedef struct { void *const *calls; extractor *x; } extractor_object;

static void track_next(extractor_track *t) { t->has_sample = t->reader && mav_reader_next(t->reader, &t->sample) == 1; }
static void track_seek(extractor *x, extractor_track *t, int64_t us) {
    mav_reader_free(t->reader);
    t->reader = mav_reader_new(x->source->media, (int)(t - x->track), us, 1);
    track_next(t);
}
static extractor_track *first_track(extractor *x) {   // the one whose sample comes first; NULL at the end of the stream
    extractor_track *best = NULL;
    for (extractor_track *t = x->track; t < x->track + x->tracks; t++)
        if (t->selected && t->has_sample && (!best || t->sample.dts_us < best->sample.dts_us)) best = t;
    return best;
}
static void extractor_end(extractor_object *self) {
    extractor *x = self->x;
    for (int i = 0; i < x->tracks; i++) mav_reader_free(x->track[i].reader);
    if (x->source) source_close(x->source);
    pthread_mutex_destroy(&x->lock);
    free(x);
}
static void extractor_delete(extractor_object *self) { extractor_end(self); delete_object(self); }
static movie_status extractor_read_through(extractor_object *self, reader *r, const char *path) {
    extractor *x = self->x;
    if (x->source) return MOVIE_IO_ERROR;
    if (!(x->source = source_open(path, r))) return MOVIE_UNSUPPORTED_MEDIA;
    int n = mav_track_count(x->source->media);
    x->tracks = n < MAX_TRACKS ? n : MAX_TRACKS;
    return MOVIE_OK;
}
static movie_status extractor_read_file(extractor_object *self, const char *path) { return extractor_read_through(self, NULL, path); }
static movie_status extractor_read_memory(void) { return MOVIE_NOT_SUPPORTED; }
static movie_status extractor_tracks(extractor_object *self, int32_t *count) {
    *count = self->x->tracks;
    return self->x->source ? MOVIE_OK : MOVIE_NO_SOURCE;
}
static movie_status extractor_describe(extractor_object *self, int i, media_data **out) {
    if (i < 0 || i >= self->x->tracks) return MOVIE_NO_TRACK;
    data_set(out, (media_data){DATA_TRACK, .track = {self->x->source->media, i}});
    return MOVIE_OK;
}
static movie_status extractor_select(extractor_object *self, int i) {
    extractor *x = self->x;
    if (i < 0 || i >= x->tracks) return MOVIE_NO_TRACK;
    HOLD(&x->lock);
    if (!x->track[i].selected) track_seek(x, &x->track[i], 0);
    x->track[i].selected = true;
    return MOVIE_OK;
}
static movie_status extractor_unselect(extractor_object *self, int i) {
    extractor *x = self->x;
    if (i < 0 || i >= x->tracks) return MOVIE_NO_TRACK;
    HOLD(&x->lock);
    mav_reader_free(x->track[i].reader);
    x->track[i] = (extractor_track){0};
    return MOVIE_OK;
}
static movie_status extractor_seek(extractor_object *self, int64_t us) {
    extractor *x = self->x;
    HOLD(&x->lock);
    for (int i = 0; i < x->tracks; i++)
        if (x->track[i].selected) track_seek(x, &x->track[i], us);
    return MOVIE_OK;
}
static movie_status there_is(const extractor_track *t) { return t ? MOVIE_OK : MOVIE_END_OF_STREAM; }
static movie_status extractor_track_index(extractor_object *self, uint64_t *out) {
    HOLD(&self->x->lock);
    const extractor_track *t = first_track(self->x);
    if (t) *out = (uint64_t)(t - self->x->track);
    return there_is(t);
}
static movie_status extractor_read(extractor_object *self, movie_buffer *out) {
    HOLD(&self->x->lock);
    const extractor_track *t = first_track(self->x);
    return t ? buffer_fill(out, t->sample.data, t->sample.size) : MOVIE_END_OF_STREAM;
}
static movie_status extractor_advance(extractor_object *self) {
    HOLD(&self->x->lock);
    extractor_track *t = first_track(self->x);
    if (t) track_next(t);
    return there_is(t);
}
static movie_status extractor_time(extractor_object *self, int64_t *us) {
    HOLD(&self->x->lock);
    const extractor_track *t = first_track(self->x);
    if (t) *us = t->sample.pts_us;
    return there_is(t);
}
static movie_status extractor_sample(extractor_object *self, media_data **out) {
    HOLD(&self->x->lock);
    const extractor_track *t = first_track(self->x);
    if (t) data_set(out, (media_data){DATA_SAMPLE, .is_key_frame = t->sample.sync});
    return there_is(t);
}
static movie_status extractor_buffered(extractor_object *self, int64_t *from, int64_t *to) {   // all of it
    *from = *to = 0;
    for (int i = 0; i < self->x->tracks; i++) {
        int64_t us = mav_track_at(self->x->source->media, i)->duration_us;
        if (us > *to) *to = us;
    }
    return MOVIE_OK;
}
static void extractor_new(extractor_object *self) {
    static void *const calls[] = {
        extractor_end, extractor_delete, extractor_read_file, extractor_read_memory, extractor_tracks, extractor_describe, extractor_select, extractor_unselect,
        extractor_seek, extractor_track_index, extractor_read, extractor_advance, extractor_time, extractor_sample, extractor_buffered, extractor_read_through,
    };
    self->calls = dm_hwrap_vt(calls, sizeof calls / sizeof *calls);
    self->x = calloc(1, sizeof *self->x);
    pthread_mutex_init(&self->x->lock, NULL);
}

// ---------- movie::Decoder ----------
enum { SLOTS = 4 };
typedef enum { SLOT_FREE, SLOT_QUEUED, SLOT_GAME } slot_state;   // queued: an input sent, an output decoded; the game's: it writes or reads it
typedef struct { slot_state state; uint8_t *data; size_t size; int64_t us; uint32_t flags; } slot;
typedef struct { int n, at[SLOTS]; } slot_queue;
typedef enum { EVENT_INPUT, EVENT_OUTPUT, EVENT_FORMAT } event_index;   // of the game's DecoderEvents
enum { TELL_INPUT = 1 << EVENT_INPUT, TELL_OUTPUT = 1 << EVENT_OUTPUT, TELL_FORMAT = 1 << EVENT_FORMAT };
typedef struct {
    pthread_mutex_t lock;
    int type;
    void **events;                       // the game fills them in after it has given them
    mav_media *media;
    int index;
    const mav_track *track;
    bool started, input_ended, output_ended;
    slot in[SLOTS], out[SLOTS];
    slot_queue sent, decoded;
    size_t in_size, out_size;
    mav_reader *reader;
    bool read_ended, read_again;         // read_again: at the time of the next input
    mav_sample unit;                     // the last one read, given out in pieces of out_size
    size_t unit_used;
    movie_status error;
} decoder;
typedef struct { void *const *calls; decoder *d; } decoder_object;

static void queue_put(slot_queue *q, int i) { q->at[q->n++] = i; }
static int queue_take(slot_queue *q) { int i = q->at[0]; memmove(q->at, q->at + 1, sizeof *q->at * (size_t)--q->n); return i; }
static int slot_in(const slot s[SLOTS], slot_state state) {   // -1: none
    for (int i = 0; i < SLOTS; i++)
        if (s[i].state == state) return i;
    return -1;
}
static bool is_games(const slot s[SLOTS], int i) { return i >= 0 && i < SLOTS && s[i].state == SLOT_GAME; }
static int64_t unit_time(const decoder *d) {
    if (d->track->kind == MAV_VIDEO) return d->unit.pts_us;
    return d->unit.pts_us + (int64_t)(d->unit_used / (2 * (size_t)d->track->channels)) * 1000000 / d->track->sample_rate;
}
static bool read_unit(decoder *d, int64_t from_us) {   // false: the track has ended
    if (d->unit_used < d->unit.size) return true;
    d->unit = (mav_sample){0};
    d->unit_used = 0;
    if (!d->reader && !d->read_ended) {
        d->reader = mav_reader_new(d->media, d->index, from_us > 0 ? from_us : 0, 0);
        if (!d->reader && from_us <= 0) {   // (from a later time: the track may end before it)
            LOG("[red] movie: track %d cannot be decoded", d->index);
            d->error = MOVIE_UNSUPPORTED_MEDIA;
        }
    }
    d->read_ended = d->read_ended || !d->reader || mav_reader_next(d->reader, &d->unit) != 1;
    if (d->read_ended) d->unit = (mav_sample){0};
    return !d->read_ended;
}
static void output(decoder *d, int o, size_t n, int64_t us, uint32_t flags) {
    slot *s = &d->out[o];
    *s = (slot){SLOT_QUEUED, s->data, n, us, flags};
    queue_put(&d->decoded, o);
}
static bool decode(decoder *d, int o, int64_t from_us) {
    if (!read_unit(d, from_us)) return false;
    size_t left = d->unit.size - d->unit_used, n = left < d->out_size ? left : d->out_size;
    memcpy(d->out[o].data, d->unit.data + d->unit_used, n);
    output(d, o, n, unit_time(d), 0);
    d->unit_used += n;
    return true;
}
static void stop_reading(decoder *d) {
    mav_reader_free(d->reader);
    d->reader = NULL;
    d->read_ended = false;
    d->unit = (mav_sample){0};
    d->unit_used = 0;
}
// Answers the inputs sent while there are free outputs; after the last input what is left of the track, then an empty output that ends the stream.
// Returns the events to set once the lock is released: the thread they wake calls back in
static unsigned pump(decoder *d) {
    unsigned tell = 0;
    int o;
    while (d->started && d->sent.n && (o = slot_in(d->out, SLOT_FREE)) >= 0) {
        slot *in = &d->in[queue_take(&d->sent)];
        bool last = in->flags & BUFFER_END_OF_STREAM;
        int64_t from = 0;
        if (d->read_again && !last && (d->read_ended || !d->reader)) {
            stop_reading(d);
            from = in->us;
        }
        bool answered = decode(d, o, from);
        d->read_again = !answered && !last;   // the game feeds on after the end of the track: it loops
        d->input_ended |= last;
        in->state = SLOT_FREE;
        tell |= TELL_INPUT | (answered ? TELL_OUTPUT : 0);
    }
    while (d->started && d->input_ended && !d->output_ended && !d->sent.n && (o = slot_in(d->out, SLOT_FREE)) >= 0) {
        if (!decode(d, o, 0)) {
            output(d, o, 0, 0, BUFFER_END_OF_STREAM);
            d->output_ended = true;
        }
        tell |= TELL_OUTPUT;
    }
    return tell;
}
static void tell_game(const decoder *d, unsigned tell) {
    void (*set)(void *) = sdk_symbol("_ZN2nn2os11SignalEventEPNS0_9EventTypeE");
    for (int i = EVENT_FORMAT; i >= EVENT_INPUT; i--)   // the format first: Unity takes the size of the frames from it
        if (tell >> i & 1 && d->events && d->events[i]) set(d->events[i]);
}
static movie_status pump_and_tell(decoder *d, unsigned tell) {   // takes the lock over
    tell |= pump(d);
    pthread_mutex_unlock(&d->lock);
    tell_game(d, tell);
    return MOVIE_OK;
}

static void forget_buffers(decoder *d) {   // what is queued, not the memory
    for (int i = 0; i < SLOTS; i++) d->in[i].state = d->out[i].state = SLOT_FREE;
    d->sent.n = d->decoded.n = 0;
    d->input_ended = d->output_ended = false;
    stop_reading(d);
}
static void close_track(decoder *d) {
    forget_buffers(d);
    for (int i = 0; i < SLOTS; i++) {
        free(d->in[i].data);
        free(d->out[i].data);
    }
    if (d->media) mav_release(d->media);
}
static void decoder_end(decoder_object *self) { close_track(self->d); pthread_mutex_destroy(&self->d->lock); free(self->d); }
static void decoder_delete(decoder_object *self) { decoder_end(self); delete_object(self); }
static int decoder_for(const mav_track *t) {
    if (!strcmp(t->mime, "video/avc")) return DECODE_H264;
    return strcmp(t->mime, "audio/mp4a-latm") ? 0 : DECODE_AAC;
}
static movie_status decoder_configure(decoder_object *self, media_data *const *track) {
    decoder *d = self->d;
    if (!has_track(*track)) return MOVIE_NOT_CONFIGURED;
    const mav_track *t = track_of(*track);
    if (decoder_for(t) != d->type) { LOG("[red] movie: decoder %d for a track of %s", d->type, t->mime); return MOVIE_UNSUPPORTED_MEDIA; }
    HOLD(&d->lock);
    close_track(d);
    d->media = (*track)->track.media;
    mav_retain(d->media);
    d->index = (*track)->track.index;
    d->track = t;
    size_t luma = (size_t)t->width * (size_t)t->height;
    d->in_size = (t->kind == MAV_VIDEO ? luma * 3 / 2 : 0) + (64 << 10);
    // One AAC packet's samples: with larger outputs the audio decoder ran ahead of its input, and video starved behind unread audio
    d->out_size = t->kind == MAV_VIDEO ? luma + (size_t)t->width * (size_t)((t->height + 1) / 2) : 1024 * 2 * (size_t)t->channels;
    for (int i = 0; i < SLOTS; i++) {
        d->in[i].data = malloc(d->in_size);
        d->out[i].data = malloc(d->out_size);
    }
    d->read_again = false;
    return MOVIE_OK;
}
static movie_status decoder_events(decoder_object *self, void **events) { self->d->events = events; return MOVIE_OK; }
static movie_status decoder_format(decoder_object *self, media_data **out) {
    if (!self->d->media) return MOVIE_NOT_CONFIGURED;
    data_set(out, (media_data){DATA_OUTPUT, .track = {self->d->media, self->d->index}});
    return MOVIE_OK;
}
static movie_status decoder_start(decoder_object *self) {
    decoder *d = self->d;
    if (!d->media) return MOVIE_NOT_CONFIGURED;
    pthread_mutex_lock(&d->lock);
    d->started = true;
    return pump_and_tell(d, TELL_INPUT | TELL_FORMAT);
}
static movie_status decoder_stop(decoder_object *self) { HOLD(&self->d->lock); self->d->started = false; return MOVIE_OK; }
static movie_status decoder_reset(decoder_object *self) {
    HOLD(&self->d->lock);
    self->d->started = false;
    forget_buffers(self->d);
    self->d->read_again = true;
    return MOVIE_OK;
}
static movie_status decoder_flush(decoder_object *self) {
    decoder *d = self->d;
    pthread_mutex_lock(&d->lock);
    forget_buffers(d);
    d->read_again = true;
    return pump_and_tell(d, d->started ? TELL_INPUT : 0);
}
static movie_status decoder_take_input(decoder_object *self, int32_t *index, int32_t *more) {
    decoder *d = self->d;
    HOLD(&d->lock);
    *index = d->started ? slot_in(d->in, SLOT_FREE) : -1;
    *more = 0;
    if (*index < 0) return MOVIE_NO_INPUT;
    d->in[*index].state = SLOT_GAME;
    for (int i = 0; i < SLOTS; i++) *more += d->in[i].state == SLOT_FREE;
    return MOVIE_OK;
}
static movie_status decoder_input(decoder_object *self, int32_t i, movie_buffer *out) {
    if (!is_games(self->d->in, i)) return MOVIE_NO_INPUT;
    buffer_set(out, self->d->in[i].data, self->d->in_size);
    return MOVIE_OK;
}
static movie_status decoder_send(decoder_object *self, int32_t i, int32_t offset, int32_t size, int64_t us, uint32_t flags) {
    (void)offset; (void)size;
    decoder *d = self->d;
    pthread_mutex_lock(&d->lock);
    if (!is_games(d->in, i)) { pthread_mutex_unlock(&d->lock); return MOVIE_NO_INPUT; }
    d->in[i] = (slot){SLOT_QUEUED, d->in[i].data, 0, us, flags};
    queue_put(&d->sent, i);
    return pump_and_tell(d, 0);
}
static movie_status decoder_take_output(decoder_object *self, int32_t *index, int64_t *us, uint32_t *flags, int32_t *more) {
    decoder *d = self->d;
    HOLD(&d->lock);
    *index = -1;
    *more = 0;
    if (!d->decoded.n) return MOVIE_NO_OUTPUT;
    slot *s = &d->out[*index = queue_take(&d->decoded)];
    s->state = SLOT_GAME;
    *us = s->us;
    *flags = s->flags;
    *more = d->decoded.n;
    return MOVIE_OK;
}
static movie_status decoder_output(decoder_object *self, int32_t i, movie_buffer *out) {
    const slot *s = self->d->out;
    return is_games(s, i) ? buffer_fill(out, s[i].data, s[i].size) : MOVIE_NO_OUTPUT;
}
static movie_status decoder_output_format(decoder_object *self, int32_t i, media_data **format) {
    return is_games(self->d->out, i) ? decoder_format(self, format) : MOVIE_NO_OUTPUT;
}
static movie_status decoder_output_with_format(decoder_object *self, int32_t i, movie_buffer *out, media_data **format) {
    movie_status s = decoder_output(self, i, out);
    return s ? s : decoder_format(self, format);
}
static movie_status decoder_output_size(decoder_object *self, int32_t *size, int32_t *alignment) {
    *size = (int32_t)self->d->out_size;
    *alignment = 256;
    return self->d->media ? MOVIE_OK : MOVIE_NOT_CONFIGURED;
}
static movie_status decoder_give_output(decoder_object *self, int32_t i) {
    decoder *d = self->d;
    pthread_mutex_lock(&d->lock);
    if (!is_games(d->out, i)) { pthread_mutex_unlock(&d->lock); return MOVIE_NO_OUTPUT; }
    d->out[i].state = SLOT_FREE;
    return pump_and_tell(d, 0);
}
static movie_status decoder_error(decoder_object *self) { return self->d->error; }
static void decoder_new(decoder_object *self, int type) {   // (Unity asks for NV12 and PCM16 in memory: nothing else is made)
    static void *const calls[] = {
        decoder_end, decoder_delete, decoder_configure, decoder_events, decoder_format, decoder_start, decoder_stop, decoder_reset, decoder_flush,
        decoder_take_input, decoder_input, decoder_send, decoder_take_output, decoder_output, decoder_output_size, decoder_give_output, decoder_error,
        decoder_output_with_format, decoder_output_format,
    };
    self->calls = dm_hwrap_vt(calls, sizeof calls / sizeof *calls);
    self->d = calloc(1, sizeof *self->d);
    self->d->type = type;
    pthread_mutex_init(&self->d->lock, NULL);
}

TAKEOVERS(k_movie) = {
    ANSWER("_ZN5movie17GetThreadPriorityEv", thread_priority), ANSWER("_ZN5movie6BufferC1Ev", buffer_new),
    ANSWER("_ZNK5movie6Buffer4DataEv", buffer_data), ANSWER("_ZNK5movie6Buffer6OffsetEv", buffer_offset),
    ANSWER("_ZNK5movie6Buffer4SizeEv", buffer_size), ANSWER("_ZN5movie6Buffer8SetRangeEii", buffer_set_range),
    ANSWER("_ZN5movie6Buffer18SetDataAndCapacityEPvm", buffer_set), ANSWER("_ZN5movie9MediaDataC1Ev", data_new),
    ANSWER("_ZN5movie9MediaDataC1ERKS0_", data_copy), ANSWER("_ZN5movie9MediaDataaSERKS0_", data_assign),
    ANSWER("_ZN5movie9MediaDataD1Ev", data_delete), ANSWER("_ZN5movie9MediaData5ClearEv", data_clear),
    ANSWER("_ZNK5movie9MediaData9FindInt32EPKcPi", find_int32), ANSWER("_ZNK5movie9MediaData9FindInt64EPKcPl", find_int64),
    ANSWER("_ZNK5movie9MediaData10FindStringEPKcPS2_", find_string), ANSWER("_ZNK5movie9MediaData8FindRectEPKcPiS3_S3_S3_", find_rect),
    ANSWER("_ZN5movie9ExtractorC1ENS_13ContainerTypeE", extractor_new), ANSWER("_ZN5movie9ExtractorD1Ev", extractor_end),
    ANSWER("_ZN5movie9Extractor13SetDataSourceEPKc", extractor_read_file), ANSWER("_ZN5movie9Extractor13GetTrackCountEPi", extractor_tracks),
    ANSWER("_ZN5movie9Extractor21GetTrackConfigurationEiPNS_9MediaDataE", extractor_describe),
    ANSWER("_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi", decoder_new),
};
