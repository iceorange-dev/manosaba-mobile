// What a program's shaders bind, pushed at each draw: the game's uniform ranges copied into the arena as the replay sees them, its storage buffers and
// textures, and the translator's own banks (Ryujinx's support buffer, a shader's constants c[1], the handle tables c[2]).
#include "vk.h"
#include "../core/uniforms.h"
#include "../../../host/game.h"

enum { BANK = 64 << 10, MAX_WRITES = 2 * VK_SH_MAXB };   // BANK: what the shaders declare for every uniform buffer
static vk_hostbuf g_zero, g_support, g_quads;
VkBuffer vk_zero_buffer(void) { return g_zero.buf; }
VkBuffer vk_quad_indices(void) { return g_quads.buf; }
void vk_bind_init(void) {
    static const uint8_t corner[6] = {0, 1, 2, 0, 2, 3};
    g_zero = vk_host_buffer(BANK); memset(g_zero.cpu, 0, BANK);
    g_support = vk_host_buffer(BANK); memset(g_support.cpu, 0, BANK);
    for (int i = 0; i < 73; i++) *(float *)(void *)(g_support.cpu + 192 + 16 * i) = 1.0f;   // render_scale
    for (int i = 0; i < 73; i++) *(float *)(void *)(g_support.cpu + 1392 + 16 * i) = 1.0f;  // render_scale_y
    g_quads = vk_host_buffer(VK_QUADS * 6 * sizeof(uint32_t)); uint32_t *ix = (uint32_t *)(void *)g_quads.cpu;
    for (uint32_t i = 0; i < VK_QUADS * 6; i++) ix[i] = i / 6 * 4 + corner[i % 6];
}

// ---------- Samplers ----------
static struct { samp_par p; VkSampler made[2]; } g_samp[1 << 12] = {[0] = {.p = {.minf = NVN_MIN_FILTER_LINEAR, .magf = NVN_MAG_FILTER_LINEAR}}};   // by ID; 0: none bound
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
void mtl_reg_samp(int id, const samp_par *p) {
    if (id <= 0 || id >= (int)(sizeof g_samp / sizeof *g_samp)) { RED_ONCE("sampler ID %d is not one of those kept", id); return; }
    pthread_mutex_lock(&g_mu); g_samp[id].p = *p; g_samp[id].made[0] = g_samp[id].made[1] = VK_NULL_HANDLE; pthread_mutex_unlock(&g_mu);
}
static VkSamplerAddressMode wrap(NVNwrapMode w) {
    switch (w) {
    case NVN_WRAP_MODE_REPEAT: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case NVN_WRAP_MODE_MIRRORED_REPEAT: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case NVN_WRAP_MODE_MIRROR_CLAMP: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_EDGE: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    case NVN_WRAP_MODE_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;   // (transparent black: the game cannot set another)
    case NVN_WRAP_MODE_CLAMP: case NVN_WRAP_MODE_CLAMP_TO_EDGE: case NVN_WRAP_MODE_LARGE: break;
    }
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}
// filters: whether the device filters the texture's format linearly; where it does not (integers, most depth formats) only nearest is allowed
static VkSampler sampler_make(const samp_par *p, bool filters) {
    NVNminFilter min = (NVNminFilter)p->minf; float most = V.props.limits.maxSamplerAnisotropy, aniso = p->aniso < most ? p->aniso : most;
    bool linear = min == NVN_MIN_FILTER_LINEAR || min == NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST || min == NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR;
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = filters && p->magf == NVN_MAG_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = filters && linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
        .mipmapMode = filters && min >= NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = wrap((NVNwrapMode)p->ws), .addressModeV = wrap((NVNwrapMode)p->wt), .addressModeW = wrap((NVNwrapMode)p->wr), .mipLodBias = p->lod_bias,
        .anisotropyEnable = filters && aniso > 1, .maxAnisotropy = aniso, .compareEnable = p->cmp_mode != 0, .compareOp = vk_compare_op(p->cmp_func),
        .maxLod = min > NVN_MIN_FILTER_LINEAR ? VK_LOD_CLAMP_NONE : 0.25f};
    VkSampler s; VK(vkCreateSampler(V.dev, &ci, NULL, &s)); return s;
}
static VkSampler sampler(uint32_t id, bool filters) {
    pthread_mutex_lock(&g_mu);
    VkSampler *s = &g_samp[id].made[filters]; if (!*s) *s = sampler_make(&g_samp[id].p, filters);
    VkSampler made = *s; pthread_mutex_unlock(&g_mu); return made;
}

// ---------- Bindings ----------
typedef union { VkDescriptorBufferInfo buffer; VkDescriptorImageInfo image; } write_info;
typedef struct { VkWriteDescriptorSet w[MAX_WRITES]; write_info info[MAX_WRITES]; uint32_t n; } writes;
static void put_buffer(writes *w, const vk_bind *b, VkBuffer buf, VkDeviceSize at, VkDeviceSize n) {
    VkDescriptorBufferInfo *info = &w->info[w->n].buffer; *info = (VkDescriptorBufferInfo){buf, at, n};
    w->w[w->n++] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b->binding, .descriptorCount = 1, .descriptorType = b->type, .pBufferInfo = info};
}
static void put_image(writes *w, const vk_bind *b, VkSampler s, VkImageView v) {
    VkDescriptorImageInfo *info = &w->info[w->n].image; *info = (VkDescriptorImageInfo){s, v, VK_IMAGE_LAYOUT_GENERAL};
    w->w[w->n++] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b->binding, .descriptorCount = 1, .descriptorType = b->type, .pImageInfo = info};
}
static uint8_t *put_arena(writes *w, const vk_bind *b, size_t n) {
    uint8_t *cpu; VkDeviceSize at = vk_arena(n, &cpu); put_buffer(w, b, vk_arena_buffer(), at, BANK); return cpu;
}
static void put_uniform(writes *w, const vk_bind *b, const p_bind_buf *u) {
    uint64_t n = u->size < BANK ? u->size : BANK;
    if (u->addr && n && vk_pool_has(u->addr, n)) un_read(u->addr, n, put_arena(w, b, n)); else put_buffer(w, b, g_zero.buf, 0, BANK);
}
static void put_storage(writes *w, const vk_bind *b, const p_bind_buf *u) {
    VkBuffer buf; VkDeviceSize at, align = V.props.limits.minStorageBufferOffsetAlignment;
    if (!u->addr || !vk_addr(u->addr, u->size, &buf, &at)) { put_buffer(w, b, g_zero.buf, 0, BANK); return; }
    VkDeviceSize past = at & (align - 1);
    if (past) RED_ONCE("a storage buffer at %#llx is not %llu-aligned: its data is shifted", (unsigned long long)u->addr, (unsigned long long)align);
    put_buffer(w, b, buf, at - past, u->size ? u->size + past : VK_WHOLE_SIZE);
}
static void put_handles(writes *w, const vk_bind *b, int stage) {   // c[2]: the texture and sampler handles bound, where the shaders look them up
    enum { SIZE = 0xA00 }; uint8_t *c2 = put_arena(w, b, SIZE); memset(c2, 0, SIZE);
    for (int i = 0; i < dm_game.nvn_c2.ntex; i++) memcpy(c2 + dm_game.nvn_c2.tex + 8 * i, &S.tex[stage][i], 4);
    for (int i = 0; i < dm_game.nvn_c2.nsamp; i++) memcpy(c2 + dm_game.nvn_c2.samp + 8 * i, &S.samp[stage][i], 4);
}
// A handle: the texture's ID in the low 20 bits, the sampler's above. An ID nobody registered is an empty slot, which reads zeros
static VkImageView view_of(uint64_t handle, vk_use use, vk_dim dim, vk_img **im) {
    tex_t t; view_t v; *im = vk_tex_by_id(handle & 0xfffff, &t, &v) ? vk_tex(&t) : NULL;
    if (!*im) return VK_NULL_HANDLE;
    vk_tex_upload(*im); return vk_tex_view(*im, &v, use, dim);
}
static void put_texture(writes *w, const vk_bind *b, uint64_t texture, uint64_t samp) {
    vk_img *im; VkImageView v = view_of(texture, VK_USE_SAMPLED, b->dim, &im);
    put_image(w, b, sampler(samp >> 20 & 0xfff, !v || im->filters), v ? v : vk_empty_view(b->dim));
}
static bool put_storage_image(writes *w, const vk_bind *b, uint64_t handle) {
    vk_img *im; VkImageView v = view_of(handle, VK_USE_STORAGE, b->dim, &im);
    if (!v) { RED_ONCE("a shader writes an image nothing is bound to: left out"); return false; }
    im->drawn |= b->written; put_image(w, b, VK_NULL_HANDLE, v); return true;
}
static bool put_stage(writes *w, const vk_sh *s) {
    int stage = s->stage;
    for (const vk_bind *b = s->b; b < s->b + s->nb; b++) switch (b->kind) {
        case VK_K_CBUF: put_uniform(w, b, &S.ubo[stage][b->reg]); break;
        case VK_K_SUPPORT: put_buffer(w, b, g_support.buf, 0, BANK); break;
        case VK_K_C1: memcpy(put_arena(w, b, s->c1_len), s->c1, s->c1_len); break;
        case VK_K_C2: put_handles(w, b, stage); break;
        case VK_K_SBUF: put_storage(w, b, &S.ssbo[stage][b->reg]); break;
        case VK_K_TEX: put_texture(w, b, S.tex[stage][b->reg], b->sampler >= 0 ? S.samp[stage][b->sampler] : S.tex[stage][b->reg]); break;
        case VK_K_TEXI: put_texture(w, b, S.img[stage][b->reg], 0); break;   // an image slot's texture, fetched
        case VK_K_IMG: if (!put_storage_image(w, b, S.img[stage][b->reg])) return false; break;
    }
    return true;
}
bool vk_bind_resources(VkCommandBuffer cb, VkPipelineBindPoint at, VkPipelineLayout layout, const vk_sh *const *sh, int n) {
    writes w; w.n = 0;
    for (int i = 0; i < n; i++) if (!put_stage(&w, sh[i])) return false;
    if (w.n) V.push(cb, at, layout, 0, w.n, w.w);
    return true;
}
VkPipelineLayout vk_layout(const vk_sh *const *sh, int n) {
    static const VkShaderStageFlags stage[STAGES] = {
        [STAGE_VERTEX] = VK_SHADER_STAGE_VERTEX_BIT, [STAGE_PIXEL] = VK_SHADER_STAGE_FRAGMENT_BIT, [STAGE_COMPUTE] = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutBinding b[MAX_WRITES]; uint32_t nb = 0;
    for (int i = 0; i < n; i++) for (int k = 0; k < sh[i]->nb; k++)
        b[nb++] = (VkDescriptorSetLayoutBinding){sh[i]->b[k].binding, sh[i]->b[k].type, 1, stage[sh[i]->stage], NULL};
    VkDescriptorSetLayoutCreateInfo si = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = nb, .pBindings = b};
    VkDescriptorSetLayout set; VK(vkCreateDescriptorSetLayout(V.dev, &si, NULL, &set));
    VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set};
    VkPipelineLayout layout; VK(vkCreatePipelineLayout(V.dev, &pi, NULL, &layout)); return layout;
}
