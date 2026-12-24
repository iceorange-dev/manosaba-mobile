// What a program's shaders bind, pushed at each draw: the game's uniform ranges copied into the arena as the replay sees them, its storage buffers and
// textures, and the translator's own banks (Ryujinx's support buffer, a shader's constants c[1], the handle tables c[2]).
#include "vk.h"
#include "../nvn_hmap.h"
#include "../core/uniforms.h"
#include "../../../host/game.h"

enum { BANK = 64 << 10, MAX_WRITES = 2 * VK_SH_MAXB };   // BANK: what the shaders declare for every uniform buffer
static vk_hostbuf g_zero, g_support, g_quads;
VkBuffer vk_zero_buffer(void) { return g_zero.buf; }
VkBuffer vk_quad_indices(void) { return g_quads.buf; }

void vk_bind_init(void) {
    if (g_zero.buf) return;
    g_zero = vk_host_buffer(BANK);
    memset(g_zero.cpu, 0, BANK);
    g_support = vk_host_buffer(BANK);
    memset(g_support.cpu, 0, BANK);
    for (int i = 0; i < 73; i++) *(float *)(g_support.cpu + 192 + 16 * i) = 1.0f;   // render_scale
    for (int i = 0; i < 73; i++) *(float *)(g_support.cpu + 1392 + 16 * i) = 1.0f;  // render_scale_y
    g_quads = vk_host_buffer(VK_QUADS * 6 * sizeof(uint32_t));
    uint32_t *ix = (uint32_t *)(void *)g_quads.cpu;
    for (uint32_t q = 0; q < VK_QUADS; q++)
        for (uint32_t k = 0; k < 6; k++) ix[6 * q + k] = 4 * q + (const uint8_t[]){0, 1, 2, 0, 2, 3}[k];
}

// ---------- Samplers ----------
static VkSamplerAddressMode wrap(int w) {
    switch (w) {
    case NVN_WRAP_MODE_REPEAT: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case NVN_WRAP_MODE_MIRRORED_REPEAT: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case NVN_WRAP_MODE_MIRROR_CLAMP: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_EDGE: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    case NVN_WRAP_MODE_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}
static VkSampler sampler_make(const samp_par *p, bool filters) {
    static const struct { bool linear, mips, mips_linear; } k_min[] = {
        [NVN_MIN_FILTER_NEAREST] = {false, false, false}, [NVN_MIN_FILTER_LINEAR] = {true, false, false},
        [NVN_MIN_FILTER_NEAREST_MIPMAP_NEAREST] = {false, true, false}, [NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST] = {true, true, false},
        [NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR] = {false, true, true}, [NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR] = {true, true, true}};
    typeof(*k_min) min = k_min[p->minf % 6];
    float most = V.props.limits.maxSamplerAnisotropy, aniso = !filters ? 1 : p->aniso > most ? most : p->aniso;
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = filters && p->magf == NVN_MAG_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = filters && min.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
        .mipmapMode = filters && min.mips_linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = wrap(p->ws), .addressModeV = wrap(p->wt), .addressModeW = wrap(p->wr), .mipLodBias = p->lod_bias, .anisotropyEnable = aniso > 1, .maxAnisotropy = aniso,
        .compareEnable = p->cmp_mode != 0, .compareOp = vk_compare_op(p->cmp_func), .minLod = p->lod_min, .maxLod = min.mips ? p->lod_max : 0.25f,
        .borderColor = p->border[0] >= 0.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : p->border[3] >= 0.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK};
    VkSampler s;
    VK(vkCreateSampler(V.dev, &ci, NULL, &s));
    return s;
}
// filters: whether the device filters the texture's format linearly; where it does not (integers, most depth formats) only nearest is allowed
static VkSampler sampler(const samp_par *p, bool filters) {
    static nvn_hmap made[2] = {{.klen = sizeof *p}, {.klen = sizeof *p}};
    VkSampler *s = nvn_hm_get(&made[filters], p);
    if (s) return *s;
    if (!(s = malloc(sizeof *s))) VDIE("no memory");
    *s = sampler_make(p, filters);
    nvn_hm_put(&made[filters], p, s);
    return *s;
}

// ---------- Bindings ----------
typedef struct {
    VkWriteDescriptorSet w[MAX_WRITES];
    union { VkDescriptorBufferInfo buffer; VkDescriptorImageInfo image; } info[MAX_WRITES];
    uint32_t n;
} writes;
static VkWriteDescriptorSet *put(writes *w, const vk_bind *b) {
    w->w[w->n] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b->binding, .descriptorCount = 1, .descriptorType = b->type,
                                        .pBufferInfo = &w->info[w->n].buffer, .pImageInfo = &w->info[w->n].image};
    return &w->w[w->n++];
}
static void put_buffer(writes *w, const vk_bind *b, VkBuffer buf, VkDeviceSize at, VkDeviceSize n) {
    w->info[w->n].buffer = (VkDescriptorBufferInfo){buf, at, n};
    put(w, b);
}
static void put_image(writes *w, const vk_bind *b, VkSampler s, VkImageView v) {
    w->info[w->n].image = (VkDescriptorImageInfo){s, v, VK_IMAGE_LAYOUT_GENERAL};
    put(w, b);
}
static void put_uniform(writes *w, const vk_bind *b, const p_bind_buf *u) {
    uint64_t n = u->size < BANK ? u->size : BANK;
    if (!u->addr || !n || !mtl_pool_has(u->addr, n)) { put_buffer(w, b, g_zero.buf, 0, BANK); return; }
    uint8_t *cpu;
    VkDeviceSize at = vk_arena(n, &cpu);
    un_read(u->addr, n, cpu);
    put_buffer(w, b, vk_arena_buffer(), at, BANK);
}
static void put_storage(writes *w, const vk_bind *b, const p_bind_buf *u) {
    VkBuffer buf;
    VkDeviceSize at, align = V.props.limits.minStorageBufferOffsetAlignment;
    if (!u->addr || !vk_addr(u->addr, u->size ? u->size : 1, &buf, &at)) { put_buffer(w, b, g_zero.buf, 0, BANK); return; }
    VkDeviceSize past = at & (align - 1);
    if (past) RED_ONCE("a storage buffer at %#llx is not %llu-aligned: its data is shifted", (unsigned long long)u->addr, (unsigned long long)align);
    put_buffer(w, b, buf, at - past, u->size ? u->size + past : VK_WHOLE_SIZE);
}
static void put_handles(writes *w, const vk_bind *b, int stage) {   // c[2]: the texture and sampler handles bound, where the shaders look them up
    enum { SIZE = 0xA00 };
    uint8_t *cpu;
    VkDeviceSize at = vk_arena(SIZE, &cpu);
    memset(cpu, 0, SIZE);
    for (int i = 0; i < dm_game.nvn_c2.ntex; i++) memcpy(cpu + dm_game.nvn_c2.tex + 8 * i, &S.tex[stage][i], 4);
    for (int i = 0; i < dm_game.nvn_c2.nsamp; i++) memcpy(cpu + dm_game.nvn_c2.samp + 8 * i, &S.samp[stage][i], 4);
    put_buffer(w, b, vk_arena_buffer(), at, BANK);
}
static void put_constants(writes *w, const vk_bind *b, const vk_sh *s) {
    uint8_t *cpu;
    VkDeviceSize at = vk_arena(s->c1_len, &cpu);
    memcpy(cpu, s->c1, s->c1_len);
    put_buffer(w, b, vk_arena_buffer(), at, BANK);
}
// A handle: the texture's ID in the low 20 bits, the sampler's above; an ID nobody registered is an empty slot, which reads zeros
static VkImageView view_of(uint64_t handle, vk_use use, vk_dim dim, vk_img **im) {
    tex_t t;
    view_t v;
    uint32_t id = handle & 0xfffff;
    *im = id && vk_tex_by_id(id + (uint32_t)S.tex_base, &t, &v) ? vk_tex(&t) : NULL;
    if (!*im) return VK_NULL_HANDLE;
    vk_tex_upload(*im);
    return vk_tex_view(*im, &v, use, dim);
}
static void put_texture(writes *w, const vk_bind *b, uint64_t texture, uint64_t samp) {
    samp_par p = {.minf = NVN_MIN_FILTER_LINEAR, .magf = NVN_MAG_FILTER_LINEAR};
    uint32_t id = (uint32_t)(samp >> 20);
    if (id) vk_samp_by_id(id + (uint32_t)S.samp_base, &p);
    vk_img *im;
    VkImageView v = view_of(texture, VK_USE_SAMPLED, b->dim, &im);
    put_image(w, b, sampler(&p, !v || im->filters), v ? v : vk_empty_view(b->dim));
}
static bool put_storage_image(writes *w, const vk_bind *b, uint64_t handle) {
    vk_img *im;
    VkImageView v = view_of(handle, VK_USE_STORAGE, b->dim, &im);
    if (!v) { RED_ONCE("a shader writes an image nothing is bound to: left out"); return false; }
    im->gpu_written |= b->written;
    put_image(w, b, VK_NULL_HANDLE, v);
    return true;
}
static bool put_stage(writes *w, const vk_sh *s) {
    int stage = s->stage;
    for (int i = 0; i < s->nb; i++) {
        const vk_bind *b = &s->b[i];
        switch (b->kind) {
        case VK_K_CBUF: put_uniform(w, b, &S.ubo[stage][b->reg]); break;
        case VK_K_SUPPORT: put_buffer(w, b, g_support.buf, 0, BANK); break;
        case VK_K_C1: put_constants(w, b, s); break;
        case VK_K_C2: put_handles(w, b, stage); break;
        case VK_K_SBUF: put_storage(w, b, &S.ssbo[stage][b->reg]); break;
        case VK_K_TEX: put_texture(w, b, S.tex[stage][b->reg], b->sampler >= 0 ? S.samp[stage][b->sampler] : S.tex[stage][b->reg]); break;
        case VK_K_TEXI: put_texture(w, b, S.img[stage][b->reg], 0); break;   // an image slot's texture, fetched
        case VK_K_IMG: if (!put_storage_image(w, b, S.img[stage][b->reg])) return false; break;
        }
    }
    return true;
}
bool vk_bind_resources(VkCommandBuffer cb, VkPipelineBindPoint at, VkPipelineLayout layout, const vk_sh *const *sh, int n) {
    writes w;
    w.n = 0;
    for (int i = 0; i < n; i++)
        if (!put_stage(&w, sh[i])) return false;
    if (w.n) V.push(cb, at, layout, 0, w.n, w.w);
    return true;
}
VkPipelineLayout vk_layout(const vk_sh *const *sh, int n) {
    VkDescriptorSetLayoutBinding b[MAX_WRITES];
    uint32_t nb = 0;
    for (int i = 0; i < n; i++) {
        VkShaderStageFlags stage = sh[i]->stage == STAGE_VERTEX ? VK_SHADER_STAGE_VERTEX_BIT : sh[i]->stage == STAGE_PIXEL ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT;
        for (int k = 0; k < sh[i]->nb; k++) b[nb++] = (VkDescriptorSetLayoutBinding){sh[i]->b[k].binding, sh[i]->b[k].type, 1, stage, NULL};
    }
    VkDescriptorSetLayoutCreateInfo si = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = nb, .pBindings = b};
    VkDescriptorSetLayout set;
    VK(vkCreateDescriptorSetLayout(V.dev, &si, NULL, &set));
    VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set};
    VkPipelineLayout layout;
    VK(vkCreatePipelineLayout(V.dev, &pi, NULL, &layout));
    return layout;
}
