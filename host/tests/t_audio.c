// link: host/runtime/plat_apple.c
// nn::audio::AudioOut (hle/hle_audio.c) over a sound card the test drives itself: it can stall, refuse and be asked for sound at will.
#include "../hle/hle_audio.c"

struct dm_flags g_flag;
static dm_config g_config = {.sound = DM_SOUND_ON};
const dm_config *dm_cfg(void) { return &g_config; }
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static _Atomic int g_signals;
void hle_bind_system_event(void *event, int autoclear) { (void)event; (void)autoclear; }
void hle_signal_system_event(void *event) { atomic_fetch_add((_Atomic int *)event, 1); }

struct sound_device { void (*fill)(void *context, void *out, uint32_t bytes); void *context; _Atomic bool runs, plays; pthread_t thread; };
static sound_device g_card;
static _Atomic bool g_refuses;
static _Atomic int g_starts, g_told_stalled;
static void *card_main(void *p) {   // 5 ms of sound every 5 ms
    sound_device *d = p;
    int16_t out[240 * 2];
    while (atomic_load(&d->runs)) {
        usleep(5000);
        if (atomic_load(&d->plays)) d->fill(d->context, out, sizeof out);
    }
    return NULL;
}
sound_device *sound_device_open(int channels, void (*fill)(void *, void *, uint32_t), void *context) {
    (void)channels;
    g_card.fill = fill;
    g_card.context = context;
    return &g_card;
}
bool sound_device_start(sound_device *d, bool stalled) {
    atomic_fetch_add(&g_starts, 1);
    atomic_fetch_add(&g_told_stalled, stalled);
    if (atomic_load(&g_refuses)) return false;
    atomic_store(&d->plays, true);
    atomic_store(&d->runs, true);
    return !pthread_create(&d->thread, NULL, card_main, d);
}
void sound_device_stop(sound_device *d) { atomic_store(&d->runs, false); pthread_join(d->thread, NULL); }
void sound_device_close(sound_device *d) { (void)d; }

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
static bool within(int ms, _Atomic int *n, int at_least) {   // *n gets there in that time
    for (; ms > 0 && atomic_load(n) < at_least; ms--) usleep(1000);
    return atomic_load(n) >= at_least;
}
static consumer consumer_of(const void *out) {
    pthread_mutex_lock(&g_lock);
    consumer c = output_of(out)->consumer;
    pthread_mutex_unlock(&g_lock);
    return c;
}

static void bytes(void) {   // pull, without a thread: the order, what is given back, silence when the game is late
    static int16_t a[] = {1, 2, 3, 4}, b[] = {5, 6}, out[6];
    int key;
    g_config.sound = DM_SOUND_SILENT;
    audio_buffer first = {a, 8, 8}, second = {b, 4, 4};
    audio_output *o = audio_open(&key, NULL, 2);
    pull(o, (uint8_t *)out, 4);
    CHECK(audio_append(o, &first) && audio_append(o, &second) && out[0] == 0);
    atomic_store(&o->started, true);
    pull(o, (uint8_t *)out, 4);
    CHECK(out[0] == 1 && out[1] == 2 && !audio_played(o));
    pull(o, (uint8_t *)out, 12);
    CHECK(out[0] == 3 && out[1] == 4 && out[2] == 5 && out[3] == 6 && out[4] == 0 && out[5] == 0);
    CHECK(audio_played(o) == &first && audio_played(o) == &second && !audio_played(o) && frames_played(&key) == 3);
    for (int i = 0; i < QUEUE; i++) audio_append(o, &first);
    CHECK(!audio_append(o, &second));
    audio_stop(o);
    CHECK(audio_played(o) == &first);
    audio_close(o);
    g_config.sound = DM_SOUND_MUTED;
    o = audio_open(&key, NULL, 2);
    atomic_store(&o->started, true);
    audio_append(o, &first);
    device_fill(o, out, 8);
    CHECK(out[0] == 0 && out[3] == 0 && audio_played(o) == &first);
    audio_close(o);
    g_config.sound = DM_SOUND_ON;
}
static void play_through(void) {
    static int16_t silence[2][240 * 2 * 2];
    audio_buffer b[2] = {{silence[0], sizeof silence[0], sizeof silence[0]}, {silence[1], sizeof silence[1], sizeof silence[1]}};   // 10 ms each
    int key;
    CHECK(open_with_event(&key, &g_signals, &(output_parameter){0}) == RES_OK && channel_count(&key) == 2 && is_stopped(&key));
    start(&key);
    CHECK(!is_stopped(&key) && consumer_of(&key) == CONSUMER_DEVICE && append(&key, &b[0]) && within(500, &g_signals, 1) && take_played(&key) == &b[0]);
    atomic_store(&g_card.plays, false);     // the system keeps the card to itself
    append(&key, &b[0]);
    CHECK(within(1000, &g_signals, 2) && consumer_of(&key) == CONSUMER_SINK && take_played(&key) == &b[0]);
    CHECK(within(1500, &g_starts, 2) && atomic_load(&g_told_stalled) == 1 && consumer_of(&key) == CONSUMER_DEVICE);
    dm_audio_suspend(1);
    CHECK(consumer_of(&key) == CONSUMER_SINK && append(&key, &b[1]) && within(500, &g_signals, 3));
    atomic_store(&g_refuses, true);
    dm_audio_suspend(0);
    CHECK(consumer_of(&key) == CONSUMER_SINK && atomic_load(&g_starts) == 3);
    atomic_store(&g_refuses, false);
    CHECK(within(1500, &g_starts, 4) && consumer_of(&key) == CONSUMER_DEVICE);
    dm_audio_reset();
    CHECK(consumer_of(&key) == CONSUMER_DEVICE && dm_audio_render_calls() > 0);
    append(&key, &b[0]);
    stop(&key);                             // what is queued comes back, with its event: FMOD waits for it
    CHECK(consumer_of(&key) == CONSUMER_NONE && take_played(&key) == &b[1] && take_played(&key) == &b[0] && within(100, &g_signals, 4));
    close_output(&key);
}
int main(void) {
    alarm(30);
    bytes();
    play_through();
    printf("t_audio: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
