// The Vulkan backend (gfx/nvn/vk) without a window, driven through nvn_backend.h as the replay does, with the shaders of mk_vk_bundle.py: a pixel is
// uniform slot 0's colour times texture slot 3; the compute shader writes storage slot 0, fetches image slot 0, stores to image slot 1
#include "../../gfx/nvn/vk/vk.h"
#include "../../gfx/tex/nvn_deswizzle.h"
#include "../../host/config.h"
#include "../../host/game.h"
#include "../../host/plat.h"
#include "check.h"
#include <android/native_window.h>
#include <sys/mman.h>
#include <unistd.h>

// ---------- The host the backend needs ----------
const dm_game_profile dm_game = {.nvn_c2 = {.tex = 0x168, .ntex = 128, .samp = 0x568, .nsamp = 128}};
const dm_config *dm_cfg(void) { static const dm_config c = {.shaders = "t_vk.dmvk", .pipeline_cache = "t_vk.cache", .fps = DM_FPS_60}; return &c; }
uint64_t now_ns(void) { return mach_absolute_time(); }
uint64_t guest_ns(void) { return now_ns(); }
size_t dm_page_size(void) { return (size_t)getpagesize(); }
ANativeWindow *front_android_window(void) { return NULL; }
static void (*g_unmap)(void *addr, size_t len);
void dm_guest_unmap_register(void (*fn)(void *addr, size_t len)) { g_unmap = fn; }

// ---------- Memory and submissions ----------
enum { POOL = 8 << 20, SIDE = 64, PIXELS = SIDE * SIDE * 4 };
static uint8_t *g_pool; static size_t g_used;
static uint64_t gpu(const void *p) { return (uint64_t)(uintptr_t)p; }
static uint8_t *take(size_t n) { uint8_t *p = g_pool + g_used; g_used += (n + 0xffff) & ~(size_t)0xffff; if (g_used > POOL) die("the test's pool is full");
    return p; }
static void *put(const void *data, size_t n) { return memcpy(take(n), data, n); }
static void finish(void) { mtl_wait(mtl_sub_commit(), UINT64_MAX); }
static tex_t texture(uint32_t side, int flags) {   // RGBA8, block linear in the pool
    static uint64_t serial; tex_t t = {.d = {.target = NVN_TEXTURE_TARGET_2D, .format = NVN_FORMAT_RGBA8, .flags = flags, .width = side, .height = side,
        .depth = 1, .levels = 1}};
    nvn_texlayout l; nvn_tex_layout(&t.d, &l); t.size = (uint32_t)l.size; t.mem = take(l.size); t.serial = ++serial; t.has_layout = true; mtl_tex_live(&t);
    return t;
}
static void paint(const tex_t *t, uint32_t rgba) {   // as the CPU does: into its storage
    uint32_t *rows = malloc((size_t)t->d.width * t->d.height * 4); for (uint32_t i = 0; i < t->d.width * t->d.height; i++) rows[i] = rgba;
    nvn_swizzle(&t->d, 0, 0, rows, (size_t)t->d.width * 4, t->mem); free(rows);
}
static p_copy_b2t copy_of(const tex_t *t, const void *buf) {
    return (p_copy_b2t){.src = gpu(buf), .tex = t, .r = {0, 0, 0, (int)t->d.width, (int)t->d.height, 1}};
}
static const uint32_t *pixels(const tex_t *t) {
    uint8_t *out = take(PIXELS); p_copy_b2t c = copy_of(t, out); mtl_sub_begin(); nvn_be_copy_t2b(&c); finish(); return (const uint32_t *)(const void *)out;
}
static bool near(uint32_t a, uint32_t b) { for (int s = 0; s < 32; s += 8) if (abs((int)(a >> s & 255) - (int)(b >> s & 255)) > 1) return false; return true; }

// ---------- Draws ----------
// The keys as S.shader holds them: "test" and a number
static const uint64_t k_vertex = 0x0100000074736574, k_pixel = 0x0200000074736574, k_compute = 0x0500000074736574;
static void set_quad(float bottom, float top) {   // across the target, counter-clockwise as NVN sees it
    const float v[4][4] = {{-1, bottom, 0, 1}, {1, bottom, 0, 1}, {1, top, 0, 1}, {-1, top, 0, 1}};
    S.vbuf[0] = (NVNbufferRange){gpu(put(v, sizeof v)), sizeof v}; S.stream[0] = (vs_st){16, 0}; S.attr[0] = (va_st){.fmt = NVN_FORMAT_RGBA32F}; S.nattr = 1;
}
static void set_target(const tex_t *t) {
    st_reset(); S.shader[STAGE_VERTEX] = k_vertex; S.shader[STAGE_PIXEL] = k_pixel; S.poly.cull = NVN_FACE_BACK;
    R.rt = (p_set_rt){.n = 1, .color = {t}}; R.set = true; R.clear_color[0] = true;
}
static const p_draw k_quad = {NVN_DRAW_PRIMITIVE_QUADS, 0, 4, 1, 0};
static uint32_t upper(const uint32_t *px) { return px[SIDE / 4 * SIDE + SIDE / 2]; }
static uint32_t lower(const uint32_t *px) { return px[3 * SIDE / 4 * SIDE + SIDE / 2]; }

static void test_memory(void) {
    bool kept = true; for (size_t i = 0; i < POOL; i += 4093) kept &= g_pool[i] == (uint8_t)(i >> 12);
    CHECK(kept && vk_pool_has(gpu(g_pool) + 100, 1000) && !vk_pool_has(gpu(g_pool) + POOL - 10, 11), "a pool holds what its pages held");
    uint8_t *a = take(4096), *b = take(4096); uint64_t *counter = put((uint64_t[2]){7, 7}, 16), seven = 7; memset(a, 0x5a, 4096); memset(b, 0, 4096);
    mtl_sub_begin(); nvn_be_copy_b2b(gpu(a), gpu(b), 4096); nvn_be_update_ub(&seven, gpu(b) + 8, 8); nvn_be_report_counter(gpu(counter));
    CHECK(counter[1] == 7 && b[0] == 0, "nothing lands before the submission has run"); finish();
    CHECK(b[0] == 0x5a && b[4095] == 0x5a && !memcmp(b + 8, &seven, 8), "a buffer copy, then an update of what it wrote, in that order");
    CHECK(!counter[0] && counter[1] > 7, "a counter: zero and the time");
}
static void test_textures(void) {
    uint8_t *in = take(PIXELS); for (int i = 0; i < PIXELS; i++) in[i] = (uint8_t)(i * 13 + 1);
    tex_t t = texture(SIDE, 0); p_copy_b2t c = copy_of(&t, in); mtl_sub_begin(); nvn_be_copy_b2t(&c); finish();
    CHECK(!memcmp(pixels(&t), in, PIXELS), "buffer to texture to buffer");
    tex_t cpu = texture(SIDE, 0); nvn_swizzle(&cpu.d, 0, 0, in, SIDE * 4, cpu.mem);
    CHECK(!memcmp(pixels(&cpu), in, PIXELS), "a texture is read from its block-linear storage");
    paint(&cpu, 0xff123456); CHECK(pixels(&cpu)[77] == 0xff123456, "... again when the storage has changed, without a call");
}
static void test_draws(void) {
    static const float yellow[4] = {1, 1, .5f, 1}, magenta[4] = {1, 0, 1, 1}; tex_t target = texture(SIDE, 0), cyan = texture(4, 0); paint(&cyan, 0xffffff00);
    const samp_par nearest = {.minf = NVN_MIN_FILTER_NEAREST, .magf = NVN_MAG_FILTER_NEAREST, .aniso = 1};
    mtl_reg_tex(5, &cyan, NULL); mtl_reg_samp(2, &nearest); void *color = put(yellow, sizeof yellow);
    mtl_sub_begin(); set_target(&target); S.ubo[STAGE_PIXEL][0] = (p_bind_buf){STAGE_PIXEL, 0, gpu(color), sizeof yellow}; S.tex[STAGE_PIXEL][3] = 5 | 2 << 20;
    set_quad(.5f, 1); nvn_be_draw(&k_quad, NULL);
    nvn_be_update_ub(magenta, gpu(color), sizeof magenta); set_quad(-1, 0);
    const uint16_t strip[4] = {0, 1, 3, 2};
    const p_draw_idx indexed = {NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP, NVN_INDEX_TYPE_UNSIGNED_SHORT, 4, 0, 0, 1, gpu(put(strip, sizeof strip))};
    nvn_be_draw(NULL, &indexed); CHECK(nvn_be_pass_open(), "an update between two draws leaves the pass open"); finish();
    const uint32_t *px = pixels(&target);
    CHECK(near(px[2 * SIDE], 0xff80ff00), "the first draw: NVN's top at the top, front faces kept, its colour times the texture's (%08x)", px[2 * SIDE]);
    CHECK(near(lower(px), 0xffff0000), "the second one, indexed, sees the update (%08x)", lower(px));
    CHECK(px[24 * SIDE] == 0, "the rest is as the pass cleared it");

    mtl_sub_begin(); set_target(&target); R.color[0][0] = 1; R.color[0][3] = 1; nvn_be_pass_end();
    R.has_scissor = true; R.scissor = (p_scissor){0, 0, SIDE, SIDE / 2}; const p_clear_color part = {0, 0xf, {0, 0, 1, 1}}; nvn_be_clear_rect(&part, NULL);
    finish(); px = pixels(&target);
    CHECK(upper(px) == 0xffff0000 && lower(px) == 0xff0000ff, "a clear without a draw, then one of a part");

    dm_gfx_shot_at(1, "t_vk.png"); mtl_present(&target, 0, (int[4]){0, 0, SIDE, SIDE}); uint8_t head[24] = {0}; FILE *f = fopen("t_vk.png", "rb");
    if (f) { fread(head, 1, 24, f); fclose(f); }
    CHECK(!memcmp(head, "\x89PNG\r\n\x1a\n", 8) && head[19] == SIDE && head[23] == SIDE, "a screenshot of the presented texture"); unlink("t_vk.png");
    vk_pipeline_cache_save(); CHECK(!access("t_vk.cache", R_OK), "the pipeline cache is saved"); unlink("t_vk.cache");
}
static void test_dispatch(void) {
    tex_t cyan = texture(4, 0), out = texture(8, NVN_TEXTURE_FLAGS_IMAGE); paint(&cyan, 0xffffff00); mtl_reg_tex(7, &cyan, NULL); mtl_reg_tex(8, &out, NULL);
    uint32_t *words = (uint32_t *)(void *)take(1024); memset(words, 0, 1024);
    mtl_sub_begin(); st_reset(); S.shader[STAGE_COMPUTE] = k_compute; S.ssbo[STAGE_COMPUTE][0] = (p_bind_buf){STAGE_COMPUTE, 0, gpu(words), 1024};
    S.img[STAGE_COMPUTE][0] = 7; S.img[STAGE_COMPUTE][1] = 8;
    nvn_be_dispatch(&(p_dispatch){2, 1, 1}); finish();
    CHECK(words[1] == 1001 && words[7] == 1007 && !words[8], "a dispatch of 2 groups of 4 writes its storage buffer");
    CHECK(words[64] == 255, "... having fetched an image slot's texture");
    CHECK(pixels(&out)[3] == 0xff000030, "... and stored to another's");
}
static uint8_t *pages(size_t n) { uint8_t *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); memset(p, 0x33, n); return p; }
static void test_dropped_pools(void) {
    const size_t half = 8 * dm_page_size(), all = 2 * half; uint8_t *p = pages(all);
    mtl_pool_add(p, all); mtl_pool_del(p); p[5] = 0x44;
    CHECK(p[5] == 0x44 && p[half] == 0x33 && !vk_pool_has(gpu(p), 16), "a dropped pool's range is the game's again");
    mtl_pool_add(p, all); CHECK(p[5] == 0x44 && p[half] == 0x33, "a new pool over it keeps what the game wrote");
    mtl_pool_del(p); g_unmap(p, half); mprotect(p + half, half, PROT_READ | PROT_WRITE);
    CHECK(p[half] == 0x33 && p[all - 1] == 0x33, "unmapped in part, the rest keeps its content");
    uint8_t *q = pages(all); mtl_pool_add(q, all); mtl_pool_del(q); g_unmap(q, all); mprotect(q, all, PROT_READ | PROT_WRITE);
    CHECK(!q[0] && !q[all - 1], "unmapped whole, it keeps nothing");
}
int main(void) {
    g_pool = mmap(NULL, POOL, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (size_t i = 0; i < POOL; i++) g_pool[i] = (uint8_t)(i >> 12);
    mtl_init(); mtl_pool_add(g_pool, POOL);
    test_memory(); test_textures(); test_draws(); test_dispatch(); test_dropped_pools(); return done();
}
