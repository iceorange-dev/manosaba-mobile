// link: @metal host/config.c
// run: MTL_DEBUG_LAYER=1 DM_MSL_DIR=build/tests/gfx/render_shaders DM_SAVE=build/tests/gfx/render_shaders/save
// The takeover from the game's side to pixels: commands recorded through NVN's functions, drawn by the Metal backend, read back. The shaders are
// t_render.metal's, stored as the translator stores the game's (a library and a description each; here the library file holds the source, compiled as
// it is loaded, which needs no Metal toolchain)
#include "../nvn/hle_nvn.c"
#include "nvn_names.h"
#include "../nvn/dmsh_chain.h"
#include "../../host/config.h"
#include <sys/stat.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
const dm_game_profile dm_game = { .id = "test", .nvn_api_major = 55, .nvn_api_minor = 15, .nvn_c2 = {0x168, 128, 0x568, 128, 0x120, 8}, .nvn_depth_mode = 1 };
uint64_t g_t0_ns; module_t g_mod[MAX_MOD]; int g_nmod;
void dm_touch_screen(int w, int h) { (void)w; (void)h; }
void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
void svc_thread_dump(void) {}
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
uint64_t guest_ns(void) { return now_ns(); }
void dm_guest_frame_tick(void) {}
const char *dm_game_ws_path(const char *rel, char *buf, unsigned long n) { snprintf(buf, n, "%s", rel); return buf; }

static int g_n, g_fail;
static void check(const char *what, uint32_t want, uint32_t got) {
    bool ok = want == got; g_n++; g_fail += !ok; printf("%-86s want %08x got %08x %s\n", what, want, got, ok ? "✓" : "✗");
}

enum { POOL = 8 << 20, W = 64, H = 32, RED = 0xff0000ff, GREEN = 0xff00ff00, BLUE = 0xffff0000, BLACK = 0xff000000 };   // (RGBA8 texels as little-endian words)
static uint8_t g_mem[POOL] __attribute__((aligned(16384)));
static size_t g_used;
static NVNdevice dev; static NVNmemoryPool pool; static NVNqueue queue; static NVNcommandBuffer cb;
static NVNtexturePool textures; static NVNsamplerPool samplers;
static ptrdiff_t take(size_t n, size_t align) {
    g_used = (g_used + align - 1) & ~(align - 1); size_t at = g_used; g_used += n; if (g_used > POOL) die("t_render.m:%d", __LINE__); return (ptrdiff_t)at;
}
static uint64_t store(const void *data, size_t n) { ptrdiff_t at = take(n, 256); memcpy(g_mem + at, data, n); return (uint64_t)(uintptr_t)(g_mem + at); }

static void add_memory(NVNcommandBuffer *c, NVNcommandBufferMemoryEvent e, size_t min, void *data) {
    // small: the lists are linked
    (void)data;
    if (e == NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY) h_nvnCommandBufferAddCommandMemory(c, &pool, take(MAX(min, (size_t)1024), 8), MAX(min, (size_t)1024));
}
static void begin(void) { h_nvnCommandBufferBeginRecording(&cb); }
static void run(void) { NVNcommandHandle h = h_nvnCommandBufferEndRecording(&cb); h_nvnQueueSubmitCommands(&queue, 1, &h); h_nvnQueueFinish(&queue); }

static NVNtexture *texture(NVNtextureTarget target, NVNformat format, int w, int h, int depth, int levels, int flags) {
    static NVNtexture made[32]; static int n; NVNtextureBuilder b; h_nvnTextureBuilderSetDevice(&b, &dev); h_nvnTextureBuilderSetDefaults(&b);
    h_nvnTextureBuilderSetTarget(&b, target); h_nvnTextureBuilderSetFormat(&b, format); h_nvnTextureBuilderSetSize3D(&b, w, h, depth);
    h_nvnTextureBuilderSetLevels(&b, levels); h_nvnTextureBuilderSetFlags(&b, flags);
    h_nvnTextureBuilderSetStorage(&b, &pool, take(h_nvnTextureBuilderGetStorageSize(&b), h_nvnTextureBuilderGetStorageAlignment(&b)));
    if (!h_nvnTextureInitialize(&made[n], &b)) die("t_render.m:%d", __LINE__);
    return &made[n++];
}
static NVNtexture *target(void) { return texture(NVN_TEXTURE_TARGET_2D, NVN_FORMAT_RGBA8, W, H, 1, 1, NVN_TEXTURE_FLAGS_COMPRESSIBLE); }
static uint32_t pixel(const NVNtexture *t, int x, int y) {
    static uint64_t to; if (!to) { const uint32_t zero = 0; to = store(&zero, 4); }
    begin(); h_nvnCommandBufferCopyTextureToBuffer(&cb, t, NULL, &(NVNcopyRegion){x, y, 0, 1, 1, 1}, to, 0); run(); return *(const uint32_t *)(uintptr_t)to;
}
static void set_target(const NVNtexture *color, const NVNtexture *depth) {
    h_nvnCommandBufferSetRenderTargets(&cb, 1, &color, NULL, depth, NULL); h_nvnCommandBufferSetViewport(&cb, 0, 0, W, H);
    h_nvnCommandBufferSetScissor(&cb, 0, 0, W, H);
}

// ---------- Shaders ----------
static NSString *g_folder;
static id<MTLLibrary> library_from_source(id<MTLDevice> self, SEL sel, NSURL *file, NSError **e) {
    (void)sel; return [self newLibraryWithSource:[NSString stringWithContentsOfURL:file encoding:NSUTF8StringEncoding error:e] options:nil error:e];
}
static NVNprogram *program(NSString *vertex, NSString *pixel_, NSString *compute) {   // each: "<entry>|<bindings, comma separated: kind:slot[:type]>"
    static NVNprogram made[16]; static int n; static uint8_t control[32][0x880]; static uint32_t code[32][32]; static int k; NVNshaderData sd[2];
    int stages = 0;
    for (NSString *s in @[vertex ?: @"", pixel_ ?: @"", compute ?: @""]) {
        if (!s.length) continue;
        const uint32_t head[9] = {0x98761234, 1, 16, 0, 0, 0, 0, 0, 0x880}, length = sizeof code[k]; memcpy(control[k], head, sizeof head);
        memcpy(control[k] + 0x704, &length, 4);
        code[k][0] = s == compute ? 0 : 0x12345678; code[k][12] = s == vertex ? 1 | 1 << 10 : 2 | 5 << 10; code[k][20] = (uint32_t)k;
        sd[stages].control = control[k]; sd[stages].data = (NVNbufferAddress)(uintptr_t)code[k]; uint8_t key[8]; shader_key(&sd[stages], key); stages++; k++;
        NSArray<NSString *> *part = [s componentsSeparatedByString:@"|"]; NSMutableArray *bindings = [NSMutableArray array];
        for (NSString *b in part[1].length ? [part[1] componentsSeparatedByString:@","] : @[]) {
            NSArray<NSString *> *f = [b componentsSeparatedByString:@":"];
            [bindings addObject:@{@"kind": f[0], @"reg": @(f[1].intValue), @"arg_id": @(bindings.count), @"msl_type": f.count > 2 ? f[2] : @"", @"rw": @([f[0] isEqual:@"sbuf"])}]; }
        NSDictionary *j = @{@"chain": @DMSH_CHAIN, @"entry": part[0], @"bindings": bindings, @"vertex_inputs": s == vertex ? @[@{@"location": @0}] : @[], @"raster": @{@"colors": s == pixel_ ? @[@0] : @[]},
                            @"c1": @"0000803f", @"threadgroup_size": @[@4, @1, @1]};   // c[1][0] = 1.0
        NSString *base = [g_folder stringByAppendingFormat:@"/%02x%02x%02x%02x%02x%02x%02x%02x_b", key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7]];
        [[NSJSONSerialization dataWithJSONObject:j options:0 error:nil] writeToFile:[base stringByAppendingString:@".json"] atomically:YES];
        [NSFileManager.defaultManager removeItemAtPath:[base stringByAppendingString:@".metallib"] error:nil];
        if (![NSFileManager.defaultManager copyItemAtPath:@"gfx/tests/t_render.metal" toPath:[base stringByAppendingString:@".metallib"] error:nil]) die("t_render.m:%d", __LINE__);
    }
    h_nvnProgramInitialize(&made[n], &dev); if (!h_nvnProgramSetShaders(&made[n], stages, sd)) die("t_render.m:%d", __LINE__);
    return &made[n++];
}

// Vertices: two floats of position each, stream 0
static void set_vertices(const float (*xy)[2], int n) {
    NVNvertexAttribState a; h_nvnVertexAttribStateSetDefaults(&a); h_nvnVertexAttribStateSetFormat(&a, NVN_FORMAT_RG32F, 0); NVNvertexStreamState s;
    h_nvnVertexStreamStateSetDefaults(&s); h_nvnVertexStreamStateSetStride(&s, 8);
    h_nvnCommandBufferBindVertexAttribState(&cb, 1, &a); h_nvnCommandBufferBindVertexStreamState(&cb, 1, &s);
    h_nvnCommandBufferBindVertexBuffer(&cb, 0, store(xy, 8 * (size_t)n), 8 * (size_t)n);
}
static const float k_quad[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
static uint64_t constant(float r, float g, float b, float a) {
    const float v[4] = {r, g, b, a}; ptrdiff_t at = take(256, 256); memcpy(g_mem + at, v, 16); return (uint64_t)(uintptr_t)(g_mem + at);
}
static void set_color(uint64_t buffer) { h_nvnCommandBufferBindUniformBuffer(&cb, NVN_SHADER_STAGE_FRAGMENT, 3, buffer, 256); }

static void test_draws(NVNprogram *flat) {
    NVNtexture *t = target(); const NVNtexture *ct = t; const float blue[4] = {0, 0, 1, 1}; const NVNtexture *const two[2] = {t, NULL}; (void)two; (void)ct;
    begin(); set_target(t, NULL); h_nvnCommandBufferClearColor(&cb, 0, blue, 15); h_nvnCommandBufferBindProgram(&cb, flat, 3); set_vertices(k_quad, 4);
    uint64_t color = constant(1, 0, 0, 1); set_color(color); h_nvnCommandBufferSetScissor(&cb, 8, 8, 16, 8);
    h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4);
    const float green[4] = {0, 1, 0, 1}; h_nvnCommandBufferUpdateUniformBuffer(&cb, color, 256, 0, 16, green);   // the draw above keeps red
    h_nvnCommandBufferSetScissor(&cb, 32, 8, 16, 8); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run();
    check("cleared, outside both scissors", BLUE, pixel(t, 2, 2)); check("a quad in its scissor", RED, pixel(t, 23, 15));
    check("... not past it", BLUE, pixel(t, 24, 15));
    check("a quad after its uniform buffer was updated in the command buffer", GREEN, pixel(t, 32, 8));

    static const uint8_t six8[6] = {0, 1, 2, 0, 2, 3}; static const uint16_t six16[6] = {1, 2, 3, 1, 3, 4}; float five[5][2] = {{9, 9}};
    memcpy(five[1], k_quad, sizeof k_quad);
    begin(); set_target(t, NULL); h_nvnCommandBufferClearColor(&cb, 0, blue, 15); set_vertices(k_quad, 4); set_color(constant(1, 0, 0, 1));
    h_nvnCommandBufferSetScissor(&cb, 0, 0, 32, H);
    h_nvnCommandBufferDrawElementsBaseVertex(&cb, NVN_DRAW_PRIMITIVE_TRIANGLES, NVN_INDEX_TYPE_UNSIGNED_BYTE, 6, store(six8, sizeof six8), 0);
    set_vertices(five, 5); set_color(color); h_nvnCommandBufferSetScissor(&cb, 32, 0, 32, H);
    h_nvnCommandBufferDrawElementsBaseVertex(&cb, NVN_DRAW_PRIMITIVE_TRIANGLES, NVN_INDEX_TYPE_UNSIGNED_SHORT, 6, store(six16, sizeof six16), 0); run();
    check("8-bit indices", RED, pixel(t, 3, 30)); check("16-bit indices", GREEN, pixel(t, 60, 3));

    begin(); set_target(t, NULL); run(); check("a pass with no clear and no draw keeps the picture", RED, pixel(t, 3, 30));
    begin(); set_target(t, NULL); h_nvnCommandBufferClearColor(&cb, 0, (const float[4]){0, 0, 0, 1}, 15); run();
    check("a clear nothing was drawn over", BLACK, pixel(t, 3, 30));
    begin(); set_target(t, NULL); h_nvnCommandBufferSetScissor(&cb, 0, 0, 4, 4); h_nvnCommandBufferClearColor(&cb, 0, blue, 1 | 4); run();
    check("a clear of red and blue in a scissor", BLUE, pixel(t, 3, 3)); check("... not outside", BLACK, pixel(t, 4, 3));
}

static void test_states(NVNprogram *flat) {
    NVNtexture *t = target(), *depth = texture(NVN_TEXTURE_TARGET_2D, NVN_FORMAT_DEPTH32F, W, H, 1, 1, NVN_TEXTURE_FLAGS_COMPRESSIBLE);
    NVNblendState blend; h_nvnBlendStateSetDefaults(&blend);
    h_nvnBlendStateSetBlendFunc(&blend, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO);
    NVNcolorState color; h_nvnColorStateSetDefaults(&color); h_nvnColorStateSetBlendEnable(&color, 0, 1);
    begin(); set_target(t, NULL); h_nvnCommandBufferClearColor(&cb, 0, (const float[4]){0, 0, 1, 1}, 15); h_nvnCommandBufferBindProgram(&cb, flat, 3);
    set_vertices(k_quad, 4); set_color(constant(1, 0, 0, 1));
    h_nvnCommandBufferBindBlendState(&cb, &blend); h_nvnCommandBufferBindColorState(&cb, &color);
    h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run();
    check("added to what is there", RED | BLUE, pixel(t, 5, 5));
    NVNchannelMaskState mask; h_nvnChannelMaskStateSetDefaults(&mask); h_nvnChannelMaskStateSetChannelMask(&mask, 0, 0, 1, 1, 1);
    h_nvnColorStateSetDefaults(&color);
    begin(); h_nvnCommandBufferBindColorState(&cb, &color); h_nvnCommandBufferBindChannelMaskState(&cb, &mask); set_target(t, NULL);
    set_color(constant(0, 1, 0, 1)); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run();
    check("red kept by the channel mask", RED | GREEN, pixel(t, 5, 5));

    NVNdepthStencilState ds; h_nvnDepthStencilStateSetDefaults(&ds); h_nvnDepthStencilStateSetDepthTestEnable(&ds, 1);
    h_nvnDepthStencilStateSetDepthWriteEnable(&ds, 1); h_nvnDepthStencilStateSetDepthFunc(&ds, NVN_DEPTH_FUNC_LESS);
    h_nvnChannelMaskStateSetDefaults(&mask); begin(); h_nvnCommandBufferBindChannelMaskState(&cb, &mask); h_nvnCommandBufferBindDepthStencilState(&cb, &ds);
    set_target(t, depth);
    h_nvnCommandBufferClearDepthStencil(&cb, 1, 1, 0, 0); set_color(constant(1, 0, 0, 1)); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4);
    set_color(constant(0, 1, 0, 1)); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run();   // the same depth is not less
    check("a second quad at the same depth fails LESS", RED, pixel(t, 5, 5)); h_nvnDepthStencilStateSetDefaults(&ds); begin();
    h_nvnCommandBufferBindDepthStencilState(&cb, &ds); run();
}

static void test_textures(NVNprogram *sample) {
    // (over one block high and wide)
    NVNtexture *t = target(), *layers = texture(NVN_TEXTURE_TARGET_2D_ARRAY, NVN_FORMAT_RGBA8, 80, 48, 3, 3, 0); static uint32_t texels[80 * 48];
    for (int level = 0; level < 3; level++) for (int layer = 0; layer < 3; layer++) {
        for (int i = 0; i < 80 * 48; i++) texels[i] = 0xff000000u | (uint32_t)layer << 16 | (uint32_t)level << 8 | (uint32_t)(i % (80 >> level));
        NVNtextureView v; h_nvnTextureViewSetDefaults(&v); h_nvnTextureViewSetLevels(&v, level, 1);
        NVNcopyRegion r = {0, 0, layer, 80 >> level, 48 >> level, 1}; h_nvnTextureWriteTexels(layers, &v, &r, texels);
    }
    NVNsamplerBuilder sb; h_nvnSamplerBuilderSetDevice(&sb, &dev); h_nvnSamplerBuilderSetDefaults(&sb); NVNsampler nearest;
    h_nvnSamplerInitialize(&nearest, &sb); h_nvnSamplerPoolRegisterSampler(&samplers, 256, &nearest);
    NVNtextureView v; h_nvnTextureViewSetDefaults(&v); h_nvnTextureViewSetLevels(&v, 1, 1); h_nvnTextureViewSetLayers(&v, 2, 1);
    h_nvnTexturePoolRegisterTexture(&textures, 256, layers, &v);
    h_nvnTextureViewSetSwizzle(&v, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_ONE, NVN_TEXTURE_SWIZZLE_ZERO, NVN_TEXTURE_SWIZZLE_ONE);
    h_nvnTexturePoolRegisterTexture(&textures, 257, layers, &v);
    #define DRAW_SAMPLED(id) do { begin(); set_target(t, NULL); h_nvnCommandBufferBindProgram(&cb, sample, 3); set_vertices(k_quad, 4); \
        h_nvnCommandBufferBindSeparateTexture(&cb, NVN_SHADER_STAGE_FRAGMENT, 5, h_nvnDeviceGetSeparateTextureHandle(&dev, id)); \
        h_nvnCommandBufferBindSeparateSampler(&cb, NVN_SHADER_STAGE_FRAGMENT, 5, h_nvnDeviceGetSeparateSamplerHandle(&dev, 256)); \
        h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run(); } while (0)
    DRAW_SAMPLED(256); check("level 1 of layer 2, texel (37, 20)", 0xff020125, pixel(t, 37, 20));   // the shader reads the texel at the pixel's position
    DRAW_SAMPLED(257); check("... through a swizzle B, 1, 0, 1", 0xff00ff02, pixel(t, 37, 20));
    // the game streams a new picture in without a call
    const tex_t *o = (const tex_t *)layers; for (size_t i = 0; i < o->size; i += 4) memcpy(o->mem + i, &(uint32_t){GREEN}, 4);
    DRAW_SAMPLED(256); check("the texture's memory rewritten with no call", GREEN, pixel(t, 37, 20));
    h_nvnTexturePoolRegisterTexture(&textures, 258, t, NULL); NVNtexture *u = target(), *drawn = t; t = u; DRAW_SAMPLED(258);
    check("a texture the GPU drew", GREEN, pixel(u, 37, 20)); (void)drawn;
}

static void test_copies(void) {
    NVNtexture *a = target(), *b = texture(NVN_TEXTURE_TARGET_2D_ARRAY, NVN_FORMAT_RGBA8, W, H, 2, 1, NVN_TEXTURE_FLAGS_COMPRESSIBLE); uint32_t texels[8 * 4];
    for (int i = 0; i < 32; i++) texels[i] = 0xff000000u + (uint32_t)i;
    uint64_t from = store(texels, sizeof texels), to = store(texels, 1), end = store(texels, 1); NVNtextureView second; h_nvnTextureViewSetDefaults(&second);
    h_nvnTextureViewSetLayers(&second, 1, 1); take(4096, 256);
    begin(); h_nvnCommandBufferCopyBufferToTexture(&cb, from, a, NULL, &(NVNcopyRegion){16, 8, 0, 8, 4, 1}, 0);
    h_nvnCommandBufferCopyTextureToTexture(&cb, a, NULL, &(NVNcopyRegion){17, 9, 0, 4, 2, 1}, b, &second, &(NVNcopyRegion){0, 0, 0, 4, 2, 1}, 0);
    h_nvnCommandBufferCopyTextureToBuffer(&cb, b, &second, &(NVNcopyRegion){1, 1, 0, 2, 1, 1}, to, 0); h_nvnCommandBufferCopyBufferToBuffer(&cb, to, end, 8, 0);
    run();
    check("buffer to texture", 0xff000000u + 8 * 3 + 7, pixel(a, 23, 11));
    check("... to a layer, to a buffer, to a buffer", 0xff000000u + 8 * 2 + 3, ((uint32_t *)(uintptr_t)end)[1]);
}

// a uniform buffer the GPU fills: 32 MB of copies ahead of it, so that it is still busy when the next submission is recorded
static void test_uniform_after_copies(NVNprogram *flat) {
    NVNtexture *t = target(); ptrdiff_t big = take(2 << 20, 256);
    uint64_t base = (uint64_t)(uintptr_t)(g_mem + big), color = constant(1, 0, 0, 1), green = constant(0, 1, 0, 1), blue = constant(0, 0, 1, 1);
    begin(); for (int i = 0; i < 32; i++) h_nvnCommandBufferCopyBufferToBuffer(&cb, base, base + (1 << 20), 1 << 20, 0);
    h_nvnCommandBufferCopyBufferToBuffer(&cb, green, color, 16, 0); NVNcommandHandle h = h_nvnCommandBufferEndRecording(&cb);
    h_nvnQueueSubmitCommands(&queue, 1, &h);
    begin(); set_target(t, NULL); h_nvnCommandBufferBindProgram(&cb, flat, 3); set_vertices(k_quad, 4); set_color(color);
    h_nvnCommandBufferSetScissor(&cb, 0, 0, 32, H); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4);
    h_nvnCommandBufferCopyBufferToBuffer(&cb, blue, color, 16, 0); h_nvnCommandBufferSetScissor(&cb, 32, 0, 32, H);
    h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4); run();
    check("a uniform buffer the submission before copies to on the GPU", GREEN, pixel(t, 5, 5));
    check("... and one the same submission copied to just before", BLUE, pixel(t, 40, 5));
}

static void test_compute(NVNprogram *add) {
    uint32_t words[8] = {1, 2, 3, 4, 5, 6, 7, 8}; uint64_t data = store(words, sizeof words);
    begin(); h_nvnCommandBufferBindProgram(&cb, add, 0x20); h_nvnCommandBufferBindStorageBuffer(&cb, NVN_SHADER_STAGE_COMPUTE, 2, data, sizeof words);
    h_nvnCommandBufferDispatchCompute(&cb, 2, 1, 1); run();
    check("a dispatch of 2 groups of 4 adds 1 (its constant) to each word", 9, ((uint32_t *)(uintptr_t)data)[7]);
}

static void test_syncs(void) {
    NVNsync s; h_nvnSyncInitialize(&s, &dev); check("a sync never fenced: waiting fails", NVN_SYNC_WAIT_RESULT_FAILED, h_nvnSyncWait(&s, 0));
    ptrdiff_t from = take(1 << 20, 256), to = take(1 << 20, 256); memset(g_mem + from, 0x5a, 1 << 20);
    uint64_t base = (uint64_t)(uintptr_t)g_mem, record = store((const uint64_t[2]){1, 0}, 16);
    begin(); h_nvnCommandBufferCopyBufferToBuffer(&cb, base + (uint64_t)from, base + (uint64_t)to, 1 << 20, 0);
    h_nvnCommandBufferReportCounter(&cb, NVN_COUNTER_TYPE_TIMESTAMP, record);
    NVNcommandHandle h = h_nvnCommandBufferEndRecording(&cb); h_nvnQueueSubmitCommands(&queue, 1, &h);
    h_nvnQueueFenceSync(&queue, &s, NVN_SYNC_CONDITION_ALL_GPU_COMMANDS_COMPLETE, 0);
    NVNsyncWaitResult r = h_nvnSyncWait(&s, 5000000000ull);
    check("a fenced sync: the copy before it is done", 1, r != NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED && g_mem[to + (1 << 20) - 1] == 0x5a);
    const uint64_t *c = (const uint64_t *)(uintptr_t)record; check("... and the counter holds 0 and the time", 1, !c[0] && c[1]);
}

static atomic_bool g_submitted;
static void *submit_later(void *h) { h_nvnQueueSubmitCommands(&queue, 1, (const NVNcommandHandle *)h); atomic_store(&g_submitted, true); return NULL; }
static void test_background(void) {
    begin(); NVNcommandHandle h = h_nvnCommandBufferEndRecording(&cb); dm_gfx_suspend(1);
    check("suspended: the GPU has nothing left to do", 1, mtl_wait(mtl_last_fence(), 0));
    pthread_t t; pthread_create(&t, NULL, submit_later, &h); usleep(100000); check("... and a submission waits", 0, atomic_load(&g_submitted));
    dm_gfx_suspend(0); pthread_join(t, NULL); check("... until the app is back", 1, atomic_load(&g_submitted));
}

static void test_present(NVNprogram *flat) {
    NVNtexture *t[2] = {target(), target()}; NVNwindowBuilder wb; h_nvnWindowBuilderSetDevice(&wb, &dev); h_nvnWindowBuilderSetDefaults(&wb);
    h_nvnWindowBuilderSetTextures(&wb, 2, t); NVNwindow w; h_nvnWindowInitialize(&w, &wb);
    char path[1024]; snprintf(path, sizeof path, "%s/t_render_shot.png", getenv("TMPDIR")); unlink(path); dm_gfx_shot_at(2, path);
    for (int i = 0; i < 2; i++) { begin(); set_target(t[i], NULL); h_nvnCommandBufferBindProgram(&cb, flat, 3); set_vertices(k_quad, 4); set_color(constant(!i, i, 0, 1)); h_nvnCommandBufferDrawArrays(&cb, NVN_DRAW_PRIMITIVE_QUADS, 0, 4);
        run(); h_nvnQueuePresentTexture(&queue, &w, i); }
    mtl_drain(); CGImageSourceRef s = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(path)], NULL);
    CGImageRef image = s ? CGImageSourceCreateImageAtIndex(s, 0, NULL) : NULL;
    CFDataRef raw = image ? CGDataProviderCopyData(CGImageGetDataProvider(image)) : NULL;
    check("the second present, as a PNG", GREEN & 0xffffff, raw ? *(const uint32_t *)CFDataGetBytePtr(raw) & 0xffffff : 0);
}

int main(void) { @autoreleasepool {
    setvbuf(stdout, NULL, _IONBF, 0); g_folder = [@(dm_cfg()->shaders) stringByAppendingPathComponent:@"b-" DMSH_CHAIN];
    [NSFileManager.defaultManager removeItemAtPath:@(dm_cfg()->shaders) error:nil];   // (also the pipeline list of the run before)
    [NSFileManager.defaultManager createDirectoryAtPath:g_folder withIntermediateDirectories:YES attributes:nil error:nil];
    Class device = object_getClass(MTLCreateSystemDefaultDevice()); SEL load = @selector(newLibraryWithURL:error:);
    class_replaceMethod(device, load, (IMP)library_from_source, method_getTypeEncoding(class_getInstanceMethod(device, load)));
    NVNdeviceBuilder db; h_nvnDeviceBuilderSetDefaults(&db); h_nvnDeviceInitialize(&dev, &db); NVNqueueBuilder qb; h_nvnQueueBuilderSetDevice(&qb, &dev);
    h_nvnQueueBuilderSetDefaults(&qb); h_nvnQueueInitialize(&queue, &qb);
    NVNmemoryPoolBuilder pb; h_nvnMemoryPoolBuilderSetDevice(&pb, &dev); h_nvnMemoryPoolBuilderSetDefaults(&pb);
    h_nvnMemoryPoolBuilderSetStorage(&pb, g_mem, POOL);
    h_nvnMemoryPoolBuilderSetFlags(&pb, NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED); h_nvnMemoryPoolInitialize(&pool, &pb);
    h_nvnTexturePoolInitialize(&textures, &pool, take(512 * 32, 4096), 512); h_nvnSamplerPoolInitialize(&samplers, &pool, take(512 * 32, 4096), 512);
    h_nvnCommandBufferInitialize(&cb, &dev); h_nvnCommandBufferSetMemoryCallback(&cb, add_memory);
    h_nvnCommandBufferAddCommandMemory(&cb, &pool, take(256, 4096), 256); h_nvnCommandBufferAddControlMemory(&cb, malloc(65536), 65536);
    NVNprogram *flat = program(@"position|", @"flat_color|cbuf:3", nil), *sample = program(@"position|", @"texel|tex:5:texture2d<float>,samp:5,c1:0", nil), *add = program(nil, nil, @"add|sbuf:2,c1:0");
    test_draws(flat); test_states(flat); test_textures(sample); test_copies(); test_uniform_after_copies(flat); test_compute(add); test_syncs();
    test_background(); test_present(flat);
    printf("%d checks, %d failed\n", g_n, g_fail); return g_fail ? 1 : 0;
} }
