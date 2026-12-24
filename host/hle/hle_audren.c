// nn::audio::AudioRenderer: Unity's video player mixes a movie's sound with it. The SDK can render in the process itself ("CPU rendering, manual
// execution"): its renderer and its CPU version of the DSP run on a thread of the host, one frame a period, and what they give the output device goes to
// an audio output. Offsets are those of the game's SDK.
#include "hle_local.h"

enum { RENDER_ON_CPU = 1, EXECUTE_MANUALLY = 1, FRAME_MAX = 1024, OUT_RATE = 48000 };
typedef struct {   // AudioRendererParameter, as far as it matters here; the SDK reads its own size of the copy
    int32_t rate, samples, _a[9], device, mode, _b[3];
} renderer_parameter;
_Static_assert(offsetof(renderer_parameter, device) == 0x2c && sizeof(renderer_parameter) == 0x40, "AudioRendererParameter");
typedef struct { uint8_t *start; size_t size; } span;
typedef struct { int samples; int16_t pcm[FRAME_MAX][2]; } frame;

static renderer_parameter in_process(const renderer_parameter *p) {
    renderer_parameter q = *p;
    q.device = RENDER_ON_CPU;
    q.mode = EXECUTE_MANUALLY;
    return q;
}
HLE_FORCE("_ZN2nn5audio30GetAudioRendererWorkBufferSizeERKNS0_22AudioRendererParameterE", "for rendering in the process", size_t, renderer_work_size,
          const renderer_parameter *p) {
    size_t (*sdk)(const renderer_parameter *) = sdk_symbol("_ZN2nn5audio30GetAudioRendererWorkBufferSizeERKNS0_22AudioRendererParameterE");
    renderer_parameter q = in_process(p);
    return sdk(&q);
}

// ---------- A frame: the SDK's commands, run by its CPU DSP; the command that hands the mix to the device tells where it is ----------
typedef struct __attribute__((packed)) { uint32_t _a, commands; const int32_t *mix; uint32_t buffers, samples, rate, _b; } command_list;
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint8_t enabled, id;
    int16_t size;
    uint8_t _a[0x120];
    const int32_t *upsampled;   // the inputs at 48 kHz when the renderer runs at another rate
    uint32_t inputs;
    int16_t input[6];           // mix buffers: left, right, centre, bass, surround left, surround right
} device_sink;
_Static_assert(sizeof(command_list) == 0x20 && offsetof(device_sink, upsampled) == 0x128 && offsetof(device_sink, input) == 0x134, "command list");
enum { COMMAND_DEVICE_SINK = 0x14, COMMAND_HEADER = 8 };
#define COMMAND_MAGIC 0xcafebabe   // (not in the enum: it would make the header's size unsigned and a negative size a large one)

static const device_sink *find_sink(span list) {
    const uint8_t *at = list.start + sizeof(command_list), *end = list.start + list.size;
    while (end - at >= (ptrdiff_t)sizeof(device_sink)) {
        const device_sink *c = (const device_sink *)at;
        if (c->magic != COMMAND_MAGIC || c->size < COMMAND_HEADER) return NULL;
        if (c->id == COMMAND_DEVICE_SINK && c->enabled) return c;
        at += c->size;
    }
    return NULL;
}
static int16_t mixed(const int32_t *const in[6], uint32_t inputs, uint32_t at, const int32_t weight[6]) {
    int64_t sum = 0;
    for (uint32_t i = 0; i < inputs; i++) sum += (int64_t)in[i][at] * weight[i];
    sum >>= 15;
    return (int16_t)(sum > INT16_MAX ? INT16_MAX : sum < INT16_MIN ? INT16_MIN : sum);
}
static void take_mix(span commands, frame *out) {
    static const int32_t left[6] = {32768, 0, 23167, 8224, 23167, 0}, right[6] = {0, 32768, 23167, 8224, 0, 23167};   // the console's downmix, 1 = 32768
    const command_list *list = (const command_list *)commands.start;
    const device_sink *sink = find_sink(commands);
    out->samples = 0;
    if (!sink || !sink->inputs || sink->inputs > 6 || list->samples > FRAME_MAX) return;
    const int32_t *in[6];
    uint32_t inputs = sink->inputs == 1 ? 2 : sink->inputs;
    for (uint32_t i = 0; i < inputs; i++) {
        uint32_t k = sink->inputs == 1 ? 0 : i;   // one input: on both sides
        in[i] = sink->upsampled && list->rate != OUT_RATE ? sink->upsampled + (size_t)k * list->samples : list->mix + (size_t)sink->input[k] * list->samples;
    }
    out->samples = (int)list->samples;
    for (uint32_t s = 0; s < list->samples; s++) {
        out->pcm[s][0] = mixed(in, inputs, s, left);
        out->pcm[s][1] = mixed(in, inputs, s, right);
    }
}

typedef struct {   // nn::audio::server::AudioRenderSystem
    uint8_t _a[0x48];
    int32_t device, mode;
    uint8_t _b[0xa8];
    span commands;
    uint8_t _c[0x1c8];
    uint8_t update_lock[];
} render_system;
_Static_assert(offsetof(render_system, commands) == 0xf8 && offsetof(render_system, update_lock) == 0x2d0, "AudioRenderSystem");
static pthread_mutex_t g_render_lock = PTHREAD_MUTEX_INITIALIZER;   // two threads render: into one command buffer
static _Atomic uint64_t g_rendered;

static Result render(render_system *system, frame *out) {
    void (*lock)(void *) = sdk_symbol("_ZN2nn2os12SdkMutexType4LockEv"), (*unlock)(void *) = sdk_symbol("_ZN2nn2os12SdkMutexType6UnlockEv");
    span (*generate)(void *, span) = sdk_symbol("_ZN2nn5audio6server17AudioRenderSystem15GenerateCommandENS_4SpanISt4byteEE");
    void (*set_time)(void *, uint32_t) = sdk_symbol("_ZN2nn5audio3dsp20CommandListProcessor17SetProcessTimeMaxEj");
    void (*set_up)(void *, const void *, size_t) = sdk_symbol("_ZN2nn5audio3dsp20CommandListProcessor5SetupEPKvm");
    void (*process)(void *) = sdk_symbol("_ZN2nn5audio3dsp20CommandListProcessor7ProcessEv");
    _Alignas(16) uint8_t processor[0x80] = {0};
    if (system->mode != EXECUTE_MANUALLY || system->device != RENDER_ON_CPU) return 0x40299;   // (the SDK's answer)
    pthread_mutex_lock(&g_render_lock);
    lock(system->update_lock);           // not while the game's update is taken in
    span commands = generate(system, system->commands);
    unlock(system->update_lock);
    atomic_fetch_add(&g_rendered, 1);
    set_time(processor, UINT32_MAX);
    set_up(processor, commands.start, commands.size);
    process(processor);
    take_mix(commands, out);
    pthread_mutex_unlock(&g_render_lock);
    return RES_OK;
}
static frame g_frame, g_early;          // the render thread's; one rendered before its time, played in place of the next
static _Atomic bool g_early_waits;
HLE_FORCE("_ZN2nn5audio6server17AudioRenderSystem29ExecuteAudioRendererRenderingEv", "with the lock its update takes", Result, renderer_execute,
          render_system *system) { return render(system, &g_frame); }
// Between two updates of the game a frame must be rendered: an effect is set up by the frame after the update that made it, and one that never was is a
// null pointer later. The console renders every 5 ms on its own; here an update that finds none since the last renders one first
HLE_FORCE("_ZN2nn5audio6server17AudioRenderSystem6UpdateEPvmS3_mPKvm", "after a frame", Result, renderer_update, render_system *system,
          void *out, size_t out_size, void *performance, size_t performance_size, const void *in, size_t in_size) {
    static uint64_t rendered_before = UINT64_MAX;
    Result (*sdk)(void *, void *, size_t, void *, size_t, const void *, size_t) = sdk_symbol("_ZN2nn5audio6server17AudioRenderSystem6UpdateEPvmS3_mPKvm");
    if (atomic_load(&g_rendered) == rendered_before) {
        static frame unheard;
        render(system, atomic_load(&g_early_waits) ? &unheard : &g_early);
        atomic_store(&g_early_waits, true);
    }
    Result r = sdk(system, out, out_size, performance, performance_size, in, in_size);
    rendered_before = atomic_load(&g_rendered);
    return r;
}

// ---------- The render thread ----------
typedef struct { void *object, *client; } renderer_handle;
static renderer_handle g_renderer;
static _Atomic bool g_open;
static void *g_thread;
static int g_samples;                   // of a frame at 48 kHz

static void next_frame(audio_buffer *b) {
    void (*execute)(renderer_handle) = sdk_symbol("_ZN2nn5audio29ExecuteAudioRendererRenderingENS0_19AudioRendererHandleE");
    const frame *f = &g_frame;
    g_frame.samples = 0;
    if (atomic_load(&g_early_waits)) f = &g_early;
    else execute(g_renderer);           // (to renderer_execute, then the game's event)
    int samples = f->samples ? f->samples : g_samples;
    b->size = (uint64_t)samples * 4;
    memset(b->data, 0, b->size);
    memcpy(b->data, f->pcm, (size_t)f->samples * 4);
    if (f == &g_early) atomic_store(&g_early_waits, false);
}
static void render_main(void *unused) {
    enum { BUFFERS = 6, AHEAD = 3 };    // a sound card takes two frames at once: it finds them, and the frames still come one a period
    static int16_t data[BUFFERS][FRAME_MAX][2];
    static audio_buffer buffer[BUFFERS];
    (void)unused;
    audio_output *out = audio_open(&g_renderer, NULL, 2);
    audio_buffer *spare[BUFFERS];
    int spares = 0;
    for (int i = 0; i < BUFFERS; i++) {
        buffer[i] = (audio_buffer){data[i], sizeof data[i], (uint64_t)g_samples * 4};
        if (i < AHEAD) audio_append(out, &buffer[i]);
        else spare[spares++] = &buffer[i];
    }
    memset(data, 0, sizeof data);
    audio_start(out);
    uint64_t period = (uint64_t)g_samples * 1000000000 / OUT_RATE, next = now_ns();
    while (atomic_load(&g_open)) {
        for (audio_buffer *b; (b = audio_played(out));) spare[spares++] = b;
        uint64_t now = now_ns();
        if (now > next + 2 * period) next = now;   // after a stall: no burst
        if (!spares || (spares < BUFFERS && now < next)) { audio_wait_played(out, spares ? next - now : period); continue; }
        next += period;
        next_frame(spare[--spares]);
        audio_append(out, spare[spares]);
    }
    audio_close(out);
}
HLE_FORCE("_ZN2nn5audio17OpenAudioRendererEPNS0_19AudioRendererHandleEPNS_2os11SystemEventERKNS0_22AudioRendererParameterEPvm", "in the process",
          Result, renderer_open, renderer_handle *handle, void *event, const renderer_parameter *p, void *work, size_t work_size) {
    Result (*sdk)(renderer_handle *, void *, const renderer_parameter *, void *, size_t) =
        sdk_symbol("_ZN2nn5audio17OpenAudioRendererEPNS0_19AudioRendererHandleEPNS_2os11SystemEventERKNS0_22AudioRendererParameterEPvm");
    renderer_parameter q = in_process(p);
    LOG("audio: a renderer at %d Hz, %d samples a frame", p->rate, p->samples);
    Result r = sdk(handle, event, &q, work, work_size);
    if (r || atomic_load(&g_open)) { LOG("[red] audio: no renderer (%#x), or a second one, which is not heard", r); return r; }
    g_renderer = *handle;
    g_samples = (int)((int64_t)p->samples * OUT_RATE / p->rate);
    atomic_store(&g_open, true);
    g_thread = dm_guest_thread_spawn(render_main, NULL, 9, 0x10000);
    return r;
}
HLE_FORCE("_ZN2nn5audio18CloseAudioRendererENS0_19AudioRendererHandleE", "after its thread", void, renderer_close, void *object, void *client) {
    void (*sdk)(renderer_handle) = sdk_symbol("_ZN2nn5audio18CloseAudioRendererENS0_19AudioRendererHandleE");
    if (object == g_renderer.object && atomic_exchange(&g_open, false)) dm_guest_thread_join(g_thread);
    sdk((renderer_handle){object, client});
}
