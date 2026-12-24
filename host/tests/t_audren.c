// The audio renderer (hle/hle_audren.c) over a stand-in for the SDK's: frames come out one a period, one is rendered between two updates of the game, the
// device command's mix is what is heard, and closing waits for the render thread.
#include "../hle/hle_audren.c"
#include <unistd.h>

uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

// ---------- The SDK ----------
enum { SAMPLES = 240 };
static int32_t g_mix[6][SAMPLES];
static struct __attribute__((packed)) { command_list head; uint8_t other[24]; device_sink sink; } g_commands;
static void commands(uint32_t inputs) {
    memset(&g_commands, 0, sizeof g_commands);
    g_commands.head = (command_list){.commands = 2, .mix = g_mix[0], .samples = SAMPLES, .rate = OUT_RATE};
    memcpy(g_commands.other, &(uint32_t){COMMAND_MAGIC}, 4);
    g_commands.other[4] = 1;
    g_commands.other[6] = sizeof g_commands.other;
    g_commands.sink = (device_sink){.magic = COMMAND_MAGIC, .enabled = 1, .id = COMMAND_DEVICE_SINK, .size = sizeof(device_sink), .inputs = inputs, .input = {0, 1, 2, 3, 4, 5}};
}
static _Alignas(16) uint8_t g_memory[0x400];
static render_system *g_system = (render_system *)g_memory;
static _Atomic int g_rendering, g_updates, g_closed_while_rendering;
static void nothing(void) {}
static span sdk_generate(void *system, span buffer) { (void)system; (void)buffer; return (span){(uint8_t *)&g_commands, sizeof g_commands}; }
static void sdk_process(void *processor) { (void)processor; atomic_store(&g_rendering, 1); usleep(500); atomic_store(&g_rendering, 0); }
static Result sdk_execute(renderer_handle h) { return renderer_execute(h.object); }
static size_t sdk_size(const renderer_parameter *p) { return p->device == RENDER_ON_CPU && p->mode == EXECUTE_MANUALLY ? 4096 : 0; }
static Result sdk_open(renderer_handle *h, void *event, const renderer_parameter *p, void *work, size_t size) {
    (void)event; (void)work; (void)size;
    *h = (renderer_handle){g_system, NULL};
    g_system->device = p->device;
    g_system->mode = p->mode;
    return RES_OK;
}
static Result sdk_update(void) { atomic_fetch_add(&g_updates, 1); return RES_OK; }
static void sdk_close(void) { atomic_store(&g_closed_while_rendering, atomic_load(&g_rendering) || g_thread == NULL); }
void *sdk_symbol(const char *name) {
    static const struct { const char *part; void *fn; } functions[] = {
        {"GenerateCommand", (void *)sdk_generate}, {"7ProcessEv", (void *)sdk_process}, {"ExecuteAudioRendererRendering", (void *)sdk_execute},
        {"WorkBufferSize", (void *)sdk_size}, {"OpenAudioRenderer", (void *)sdk_open}, {"6UpdateE", (void *)sdk_update}, {"CloseAudioRenderer", (void *)sdk_close}};
    for (size_t i = 0; i < sizeof functions / sizeof *functions; i++)
        if (strstr(name, functions[i].part)) return functions[i].fn;
    return (void *)nothing;
}
void *dm_guest_thread_spawn(void (*fn)(void *), void *arg, int priority, size_t stack) {
    (void)arg; (void)priority; (void)stack;
    pthread_t *t = malloc(sizeof *t);
    pthread_create(t, NULL, (void *(*)(void *))(void *)fn, NULL);
    return t;
}
void dm_guest_thread_join(void *t) { pthread_join(*(pthread_t *)t, NULL); }

// ---------- The output: hands two buffers back at once every 10 ms, as a sound card does ----------
struct audio_output { audio_buffer *queued[8]; _Atomic int n; };
static audio_output g_out;
static int16_t g_heard[2];
audio_output *audio_open(const void *key, void *event, int channels) { (void)key; (void)event; (void)channels; return &g_out; }
void audio_start(audio_output *o) { (void)o; }
void audio_close(audio_output *o) { o->n = 0; }
bool audio_append(audio_output *o, audio_buffer *b) { memcpy(g_heard, b->data, sizeof g_heard); CHECK(b->size == SAMPLES * 4); o->queued[o->n++] = b; return true; }
audio_buffer *audio_played(audio_output *o) {
    static uint64_t next;
    static int give;
    uint64_t now = now_ns();
    if (now >= next) { next = (next ? next : now) + 10000000; give = 2; }
    if (!give || !o->n) { give = 0; return NULL; }
    give--;
    audio_buffer *b = o->queued[0];
    memmove(o->queued, o->queued + 1, sizeof *o->queued * (size_t)--o->n);
    return b;
}
void audio_wait_played(audio_output *o, uint64_t ns) { (void)o; usleep((useconds_t)(ns < 1000000 ? ns : 1000000) / 1000); }

int main(void) {
    alarm(20);
    frame f;
    for (int s = 0; s < SAMPLES; s++)
        for (int c = 0; c < 6; c++) g_mix[c][s] = 1000 * (c + 1);
    commands(2);
    take_mix((span){(uint8_t *)&g_commands, sizeof g_commands}, &f);
    CHECK(f.samples == SAMPLES && f.pcm[7][0] == 1000 && f.pcm[7][1] == 2000);
    commands(6);   // left + 0.707 centre + 0.251 bass + 0.707 surround left
    take_mix((span){(uint8_t *)&g_commands, sizeof g_commands}, &f);
    CHECK(abs(f.pcm[0][0] - 7660) <= 1 && abs(f.pcm[0][1] - 9367) <= 1);
    g_mix[0][0] = 40000;
    commands(1);
    take_mix((span){(uint8_t *)&g_commands, sizeof g_commands}, &f);
    CHECK(f.pcm[0][0] == 32767 && f.pcm[0][1] == 32767 && f.pcm[1][0] == 1000 && f.pcm[1][1] == 1000);
    g_commands.sink.magic = 0;
    take_mix((span){(uint8_t *)&g_commands, sizeof g_commands}, &f);
    CHECK(f.samples == 0);
    take_mix((span){(uint8_t *)&g_commands, 60}, &f);
    CHECK(f.samples == 0);

    g_mix[0][0] = 1000;
    commands(2);
    renderer_parameter p = {.rate = OUT_RATE, .samples = SAMPLES};
    renderer_handle h;
    CHECK(renderer_work_size(&p) == 4096 && renderer_open(&h, NULL, &p, NULL, 0) == RES_OK);
    uint64_t began = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), frames;
    for (int ms = 0; (frames = atomic_load(&g_rendered)) < 60 && ms < 10000; ms++) usleep(1000);
    uint64_t due = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - began) / 5000000;   // a frame is 5 ms
    CHECK(frames >= 60 && frames <= due + 15);   // rendered at the pace they are played, a few ahead; slower on a busy machine
    CHECK(g_heard[0] == 1000 && g_heard[1] == 2000);
    for (int i = 0; i < 3; i++) {
        uint64_t before = atomic_load(&g_rendered);
        renderer_update(g_system, NULL, 0, NULL, 0, NULL, 0);
        renderer_update(g_system, NULL, 0, NULL, 0, NULL, 0);
        CHECK(atomic_load(&g_rendered) > before);
    }
    CHECK(atomic_load(&g_updates) == 6);
    renderer_close(h.object, h.client);
    frames = atomic_load(&g_rendered);
    usleep(20000);
    CHECK(!g_closed_while_rendering && atomic_load(&g_rendered) == frames);
    printf("t_audren: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
