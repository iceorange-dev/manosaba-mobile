// nn::audio::AudioOut: the game (FMOD) queues PCM buffers, takes the played ones back and waits on an event for them. The sound card plays them; a silent
// sink takes them at the same pace while there is none, the app is in the background, or the system keeps the card to itself (a call, Siri).
#include "hle_local.h"
#include "plat.h"
#include <unistd.h>

enum { OUTPUTS = 8, QUEUE = 64, RATE = 48000, FORMAT_PCM16 = 2 };
typedef struct { audio_buffer *slot[QUEUE]; _Atomic uint32_t head, tail; } buffer_queue;   // one side puts, the other takes: no lock on the audio thread
typedef enum { CONSUMER_NONE, CONSUMER_DEVICE, CONSUMER_SINK } consumer;
struct audio_output {
    _Atomic(const void *) key;                   // NULL: free
    int channels;
    void *event;
    _Atomic bool started, closing, sink_runs;
    buffer_queue queued, played;
    pthread_mutex_t game;                        // the game's end of the queues
    uint64_t position;                           // bytes of the first queued buffer played so far
    _Atomic uint64_t bytes_played, calls;        // since the start; times the device asked for sound
    dm_sem released;                             // posted with every buffer played
    pthread_t notifier, sink;
    // Under g_lock
    consumer consumer;
    sound_device *device;
    bool stalled;                                // it had stopped asking
    uint64_t calls_seen, calls_ns, retry_ns, retry_ms;
};
static audio_output g_output[OUTPUTS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   // who plays an output changes only under it
static bool g_suspended;
static _Atomic uint64_t g_device_calls;
uint64_t dm_audio_render_calls(void) { return atomic_load(&g_device_calls); }

// ---------- Queues ----------
static bool queue_put(buffer_queue *q, audio_buffer *b) {
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    if (tail - atomic_load_explicit(&q->head, memory_order_acquire) == QUEUE) return false;
    q->slot[tail % QUEUE] = b;
    atomic_store_explicit(&q->tail, tail + 1, memory_order_release);
    return true;
}
static audio_buffer *queue_first(buffer_queue *q) {
    uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
    return head == atomic_load_explicit(&q->tail, memory_order_acquire) ? NULL : q->slot[head % QUEUE];
}
static void queue_take(buffer_queue *q) { atomic_fetch_add_explicit(&q->head, 1, memory_order_release); }

static void first_played(audio_output *o) {
    if (!queue_put(&o->played, queue_first(&o->queued))) die("audio: the game takes no played buffer back");
    queue_take(&o->queued);
    o->position = 0;
}
static void pull(audio_output *o, uint8_t *to, uint64_t n) {   // the next n bytes; silence when the game is late
    bool released = false;
    while (n) {
        const audio_buffer *b = atomic_load(&o->started) ? queue_first(&o->queued) : NULL;
        if (!b) { memset(to, 0, n); break; }
        uint64_t k = b->size - o->position < n ? b->size - o->position : n;
        memcpy(to, (const uint8_t *)b->data + o->position, k);
        atomic_fetch_add(&o->bytes_played, k);
        to += k;
        n -= k;
        o->position += k;
        if (o->position < b->size) continue;
        first_played(o);
        released = true;
    }
    if (released) dm_sem_post(o->released);
}

// ---------- Who plays an output (under g_lock) ----------
static void device_fill(void *p, void *out, uint32_t bytes) {
    audio_output *o = p;
    atomic_fetch_add(&g_device_calls, 1);
    atomic_fetch_add(&o->calls, 1);
    pull(o, out, bytes);
    if (dm_cfg()->sound == DM_SOUND_MUTED) memset(out, 0, bytes);
}
static void *sink_main(void *p) {
    enum { PERIOD = 5000000, LATE = 100000000 };
    audio_output *o = p;
    uint8_t scratch[RATE / 200 * 2 * 2];
    for (uint64_t next = now_ns(); atomic_load(&o->sink_runs);) {
        uint64_t now = now_ns();
        next = (now > next + LATE ? now : next) + PERIOD;   // after a suspension from now on, not all it missed at once
        if (next > now) usleep((useconds_t)((next - now) / 1000));
        pull(o, scratch, (uint64_t)RATE / 200 * 2 * (uint64_t)o->channels);
    }
    return NULL;
}
static void play_to_sink(audio_output *o) {
    atomic_store(&o->sink_runs, true);
    if (pthread_create(&o->sink, NULL, sink_main, o)) die("audio: no thread for the silent sink");
    o->consumer = CONSUMER_SINK;
}
static void stop_consumer(audio_output *o) {
    switch (o->consumer) {
    case CONSUMER_NONE: break;
    case CONSUMER_DEVICE: sound_device_stop(o->device); break;
    case CONSUMER_SINK:
        atomic_store(&o->sink_runs, false);
        pthread_join(o->sink, NULL);
        break;
    }
    o->consumer = CONSUMER_NONE;
}
enum { FIRST_RETRY_MS = 1000, LAST_RETRY_MS = 8000 };
static void retry_later(audio_output *o, uint64_t now) {
    play_to_sink(o);
    o->retry_ns = now + o->retry_ms * 1000000;
    o->retry_ms = o->retry_ms * 2 < LAST_RETRY_MS ? o->retry_ms * 2 : LAST_RETRY_MS;
}
static void play(audio_output *o, uint64_t now) {
    bool stalled = o->stalled;
    o->stalled = false;
    o->calls_seen = atomic_load(&o->calls);
    o->calls_ns = now;
    if (o->device && !g_suspended && sound_device_start(o->device, stalled)) o->consumer = CONSUMER_DEVICE;
    else retry_later(o, now);
}
static void play_anew(audio_output *o) {
    stop_consumer(o);
    o->retry_ms = FIRST_RETRY_MS;
    if (atomic_load(&o->started)) play(o, now_ns());
}

// iOS stops asking a unit for sound, without a word, when another session takes over; the game would wait for its buffers for good
enum { TICK_MS = 50, STALL_MS = 200 };
static void watch(audio_output *o, uint64_t now, bool late) {
    uint64_t calls = atomic_load(&o->calls);
    if (o->consumer == CONSUMER_SINK && now >= o->retry_ns) {
        stop_consumer(o);
        play(o, now);
    } else if (o->consumer == CONSUMER_DEVICE && (late || calls != o->calls_seen)) {
        o->calls_seen = calls;
        o->calls_ns = now;
        if (!late) o->retry_ms = FIRST_RETRY_MS;
    } else if (o->consumer == CONSUMER_DEVICE && now - o->calls_ns > STALL_MS * 1000000ull) {
        LOG("[red] audio: the device stopped asking for sound: silent, trying it again");
        stop_consumer(o);
        o->stalled = true;
        retry_later(o, now);
    }
}
static void *watchdog(void *unused) {
    (void)unused;
    for (uint64_t before = now_ns();;) {
        usleep(TICK_MS * 1000);
        uint64_t now = now_ns();
        bool late = now - before > STALL_MS * 1000000ull;   // the whole process stood still: nothing to learn from that
        before = now;
        pthread_mutex_lock(&g_lock);
        for (audio_output *o = g_output; o < g_output + OUTPUTS; o++)
            if (atomic_load(&o->key) && o->device && !g_suspended) watch(o, now, late);
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}
static void watchdog_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, watchdog, NULL)) die("audio: no thread for the watchdog");
    pthread_detach(t);
}

void dm_audio_suspend(int on) {   // the background or an interruption begins (1), ends (0)
    HOLD(&g_lock);
    if (g_suspended == (on != 0)) return;
    g_suspended = on;
    for (audio_output *o = g_output; o < g_output + OUTPUTS; o++)
        if (atomic_load(&o->key) && o->device) play_anew(o);
    LOG("audio %s", on ? "paused" : "resumed");
}
static void find_device(audio_output *o) {
    if (dm_cfg()->sound != DM_SOUND_SILENT && !(o->device = sound_device_open(o->channels, device_fill, o))) LOG("[red] audio: no sound card: silent");
}
void dm_audio_reset(void) {   // iOS's media services were reset: every unit is invalid
    HOLD(&g_lock);
    for (audio_output *o = g_output; o < g_output + OUTPUTS; o++) {
        if (!atomic_load(&o->key) || !o->device) continue;
        stop_consumer(o);
        sound_device_close(o->device);
        find_device(o);
        play_anew(o);
    }
}

// ---------- An output ----------
static void *notify(void *p) {   // the event is a kernel call, which the audio thread must not make
    audio_output *o = p;
    while (dm_sem_wait(o->released, -1) && !atomic_load(&o->closing)) hle_signal_system_event(o->event);
    return NULL;
}
static audio_output *output_of(const void *key) {
    for (audio_output *o = g_output; o < g_output + OUTPUTS; o++)
        if (atomic_load(&o->key) == key) return o;
    die("audio: no such output, or all %d are in use", OUTPUTS);
}
audio_output *audio_open(const void *key, void *event, int channels) {
    if (event) hle_bind_system_event(event, 1);
    pthread_mutex_lock(&g_lock);
    audio_output *o = output_of(NULL);
    *o = (audio_output){.channels = channels, .event = event, .released = dm_sem_new(), .retry_ms = FIRST_RETRY_MS};
    pthread_mutex_init(&o->game, NULL);
    find_device(o);
    if (event) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        dm_attr_interactive(&a);
        if (pthread_create(&o->notifier, &a, notify, o)) die("audio: no thread for the event");
        pthread_attr_destroy(&a);
    }
    atomic_store(&o->key, key);
    pthread_mutex_unlock(&g_lock);
    LOG("audio: %d channels to %s", channels, o->device ? "the sound card" : "a silent sink");
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (o->device) pthread_once(&once, watchdog_start);
    return o;
}
void audio_start(audio_output *o) {
    HOLD(&g_lock);
    if (atomic_load(&o->started)) return;
    atomic_store(&o->bytes_played, 0);
    atomic_store(&o->started, true);
    play_anew(o);
}
void audio_stop(audio_output *o) {   // FMOD stops an output and then waits for its thread, which waits for the event of a buffer
    pthread_mutex_lock(&g_lock);
    atomic_store(&o->started, false);
    stop_consumer(o);
    bool left = queue_first(&o->queued);
    while (queue_first(&o->queued)) first_played(o);
    pthread_mutex_unlock(&g_lock);
    if (left) dm_sem_post(o->released);
}
void audio_close(audio_output *o) {
    audio_stop(o);
    atomic_store(&o->closing, true);
    dm_sem_post(o->released);
    if (o->event) pthread_join(o->notifier, NULL);
    pthread_mutex_lock(&g_lock);
    if (o->device) sound_device_close(o->device);
    dm_sem_free(o->released);
    pthread_mutex_destroy(&o->game);
    atomic_store(&o->key, NULL);
    pthread_mutex_unlock(&g_lock);
}
bool audio_append(audio_output *o, audio_buffer *b) { HOLD(&o->game); return queue_put(&o->queued, b); }
audio_buffer *audio_played(audio_output *o) {
    HOLD(&o->game);
    audio_buffer *b = queue_first(&o->played);
    if (b) queue_take(&o->played);
    return b;
}
void audio_wait_played(audio_output *o, uint64_t ns) { dm_sem_wait(o->released, (int64_t)ns); }

// ---------- nn::audio ----------
typedef struct { int32_t rate; uint16_t channels, _pad; } output_parameter;   // 0: the console's, 48 kHz stereo
static Result open_with_event(const void *out, void *event, const output_parameter *p) {
    int channels = p->channels ? p->channels : 2;
    if ((p->rate && p->rate != RATE) || channels > 2) die("audio: %d channels at %d Hz are not played here", channels, p->rate);
    audio_open(out, event, channels);
    return RES_OK;
}
static Result open_without(const void *out, const output_parameter *p) { return open_with_event(out, NULL, p); }
static Result start(const void *out) { audio_start(output_of(out)); return RES_OK; }
static void stop(const void *out) { audio_stop(output_of(out)); }
static void close_output(const void *out) { audio_close(output_of(out)); }
static bool append(const void *out, audio_buffer *b) { return audio_append(output_of(out), b); }
static audio_buffer *take_played(const void *out) { return audio_played(output_of(out)); }
static int is_stopped(const void *out) { return !atomic_load(&output_of(out)->started); }   // AudioOutState: 0 started, 1 stopped
static int channel_count(const void *out) { return output_of(out)->channels; }
static int64_t frames_played(const void *out) {
    const audio_output *o = output_of(out);
    return (int64_t)(atomic_load(&o->bytes_played) / (2 * (unsigned)o->channels));
}
static int rate(void) { return RATE; }
static int format(void) { return FORMAT_PCM16; }
static void default_parameter(output_parameter *p) { *p = (output_parameter){0}; }
static int list_outputs(char name[256], int max) {
    if (max > 0) strncpy(name, "DeviceOut", 256);
    return max > 0;
}
static void set_buffer(audio_buffer *b, void *data, uint64_t capacity, uint64_t size) { *b = (audio_buffer){data, capacity, size}; }
static void *buffer_data(const audio_buffer *b) { return b->data; }
static uint64_t buffer_size(const audio_buffer *b) { return b->size; }
TAKEOVERS(k_audio_out) = {
    ANSWER("_ZN2nn5audio27InitializeAudioOutParameterEPNS0_17AudioOutParameterE", default_parameter),
    ANSWER("_ZN2nn5audio13ListAudioOutsEPNS0_12AudioOutInfoEi", list_outputs),
    ANSWER("_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutEPNS_2os11SystemEventERKNS0_17AudioOutParameterE", open_with_event),
    ANSWER("_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE", open_without),
    ANSWER("_ZN2nn5audio13StartAudioOutEPNS0_8AudioOutE", start), ANSWER("_ZN2nn5audio12StopAudioOutEPNS0_8AudioOutE", stop),
    ANSWER("_ZN2nn5audio13CloseAudioOutEPNS0_8AudioOutE", close_output), ANSWER("_ZN2nn5audio16GetAudioOutStateEPKNS0_8AudioOutE", is_stopped),
    ANSWER("_ZN2nn5audio21GetAudioOutSampleRateEPKNS0_8AudioOutE", rate),
    ANSWER("_ZN2nn5audio23GetAudioOutChannelCountEPKNS0_8AudioOutE", channel_count),
    ANSWER("_ZN2nn5audio23GetAudioOutSampleFormatEPKNS0_8AudioOutE", format),
    ANSWER("_ZN2nn5audio28GetAudioOutPlayedSampleCountEPKNS0_8AudioOutE", frames_played),
    ANSWER("_ZN2nn5audio20AppendAudioOutBufferEPNS0_8AudioOutEPNS0_14AudioOutBufferE", append),
    ANSWER("_ZN2nn5audio25GetReleasedAudioOutBufferEPNS0_8AudioOutE", take_played),
    ANSWER("_ZN2nn5audio21SetAudioOutBufferInfoEPNS0_14AudioOutBufferEPvmm", set_buffer),
    ANSWER("_ZN2nn5audio28GetAudioOutBufferDataPointerEPKNS0_14AudioOutBufferE", buffer_data),
    ANSWER("_ZN2nn5audio25GetAudioOutBufferDataSizeEPKNS0_14AudioOutBufferE", buffer_size),
};
