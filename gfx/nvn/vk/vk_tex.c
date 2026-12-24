// Images and the descriptor pools' entries. An image belongs to a storage and a description of it, not to a texture object: the game makes a new object
// on the same storage without registering its ID again, and streams new contents into a storage without any call. So a few KB spread over the storage
// are hashed at each submission that samples it, and the storage is uploaded again when they differ, unless the GPU wrote the image.
#include "vk.h"
#include "../../tex/nvn_deswizzle.h"

enum { MAX_IMAGES = 4096, KEPT_SUBMISSIONS = 16, HASH_SAMPLES = 256, HASH_BYTES = 64 };
static vk_img *g_img[MAX_IMAGES];
static int g_nimg;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   // g_img, the refs and the descriptor tables; an image's rest is the replay's

// ---------- Making images ----------
static VkFormatFeatureFlags features(VkFormat f) {
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(V.pd, f, &p);
    return p.optimalTilingFeatures;
}
static VkImageAspectFlags aspect_of(VkFormat f) {
    switch ((int)f) {
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}
static VkFormat supported(VkFormat f) {   // a depth format the device lacks: the widest with the same planes
    VkImageAspectFlags a = aspect_of(f);
    if (a == VK_IMAGE_ASPECT_COLOR_BIT || features(f) & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return f;
    return a & VK_IMAGE_ASPECT_STENCIL_BIT ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D32_SFLOAT;
}
static VkFormat srgb_twin(VkFormat f) {
    switch ((int)f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}
static VkImageUsageFlags usage_of(VkFormatFeatureFlags f, bool image) {
    VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) u |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (f & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (f & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) u |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (image && f & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) u |= VK_IMAGE_USAGE_STORAGE_BIT;
    return u;
}
static uint32_t at_least_1(uint32_t v) { return v ? v : 1; }
static bool make(vk_img *im) {
    const nvn_texdesc *d = &im->d;
    nvn_texlayout L;
    nvn_tex_layout(d, &L);
    bool volume = d->target == NVN_TEXTURE_TARGET_3D, row = d->target == NVN_TEXTURE_TARGET_1D || d->target == NVN_TEXTURE_TARGET_1D_ARRAY;
    im->fmt = supported(vk_fmt(d->format, NULL));
    im->aspect = aspect_of(im->fmt);
    im->type = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    im->w = at_least_1(d->width);
    im->h = row ? 1 : at_least_1(d->height);
    im->depth = volume ? at_least_1(d->depth) : 1;
    im->layers = volume ? 1 : at_least_1(L.layers);
    im->levels = at_least_1(d->levels);
    VkFormatFeatureFlags f = features(im->fmt);
    im->filters = f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    // The sRGB twin is listed rather than any format allowed: an Adreno keeps its framebuffer compression then
    VkFormat formats[2] = {im->fmt, srgb_twin(im->fmt)};
    VkImageFormatListCreateInfo list = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, .viewFormatCount = 2, .pViewFormats = formats};
    VkImageCreateFlags flags = formats[1] ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
    if (volume) flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    else if (im->layers >= 6 && im->w == im->h) flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, formats[1] ? &list : NULL, .flags = flags, .imageType = im->type, .format = im->fmt,
                            .extent = {im->w, im->h, im->depth}, .mipLevels = im->levels, .arrayLayers = im->layers, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage_of(f, d->flags & NVN_TEXTURE_FLAGS_IMAGE)};
    if (d->samples > 1) RED_ONCE("a multisampled texture is made with one sample");
    if (!f || vkCreateImage(V.dev, &ci, NULL, &im->img) != VK_SUCCESS || !(im->memory = vk_alloc_image(im->img))) {
        VLOG("[red] no image for a %ux%ux%u texture of format %#x (%d)", im->w, im->h, im->depth, d->format, (int)im->fmt);
        im->refused = true;
        return false;
    }
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                               .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = im->img,
                               .subresourceRange = {im->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(vk_pre(), &di);
    return true;
}
static void destroy(vk_img *im) {
    for (int i = 0; i < im->nviews; i++) vkDestroyImageView(V.dev, im->views[i].view, NULL);
    vkDestroyImage(V.dev, im->img, NULL);
    vkFreeMemory(V.dev, im->memory, NULL);
    free(im);
}

// ---------- The table ----------
static vk_img *entry_locked(const tex_t *t) {
    uint64_t at = t->mem ? (uint64_t)(uintptr_t)t->mem : t->serial;
    for (int i = 0; i < g_nimg; i++)
        if (g_img[i]->at == at && !memcmp(&g_img[i]->d, &t->d, sizeof t->d)) return g_img[i];
    if (g_nimg == MAX_IMAGES) VDIE("more than %d textures", MAX_IMAGES);
    vk_img *im = calloc(1, sizeof *im);
    if (!im) VDIE("no memory");
    *im = (vk_img){.at = at, .d = t->d, .mem = t->mem, .size = t->size, .last_use = nvn_be_sub_fence()};
    return g_img[g_nimg++] = im;
}
void mtl_tex_live(const tex_t *t) {
    pthread_mutex_lock(&g_mu);
    vk_img *im = entry_locked(t);
    if (!im->refs++) im->gpu_written = im->uploaded = false;
    pthread_mutex_unlock(&g_mu);
}
void mtl_tex_release(const tex_t *t) {
    if (!t->serial) return;
    pthread_mutex_lock(&g_mu);
    vk_img *im = entry_locked(t);
    if (im->refs) im->refs--;
    pthread_mutex_unlock(&g_mu);
}
void mtl_tex_written(const tex_t *t) {
    pthread_mutex_lock(&g_mu);
    vk_img *im = entry_locked(t);
    im->gpu_written = im->uploaded = false;
    pthread_mutex_unlock(&g_mu);
}
void vk_tex_sweep(void) {   // (at most SLOTS submissions run on the GPU: an image unused for longer is free)
    uint64_t now = nvn_be_sub_fence();
    pthread_mutex_lock(&g_mu);
    for (int i = g_nimg - 1; i >= 0; i--) {
        if (g_img[i]->refs || g_img[i]->last_use + KEPT_SUBMISSIONS > now) continue;
        destroy(g_img[i]);
        g_img[i] = g_img[--g_nimg];
    }
    pthread_mutex_unlock(&g_mu);
}
vk_img *vk_tex(const tex_t *t) {
    if (!t || !t->serial) return NULL;
    pthread_mutex_lock(&g_mu);
    vk_img *im = entry_locked(t);
    im->last_use = nvn_be_sub_fence();
    pthread_mutex_unlock(&g_mu);
    if (im->refused || (!im->img && !make(im))) return NULL;
    return im;
}
const vk_img *vk_tex_drawn(const tex_t *t) {
    pthread_mutex_lock(&g_mu);
    const vk_img *im = entry_locked(t);
    pthread_mutex_unlock(&g_mu);
    return im->gpu_written ? im : NULL;
}

// ---------- Uploads ----------
static uint64_t content_hash(const uint8_t *p, uint32_t size) {
    uint32_t step = size / HASH_SAMPLES & ~(uint32_t)(HASH_BYTES - 1);
    if (!step) step = HASH_BYTES;
    uint64_t h = size;
    for (uint32_t at = 0; at + HASH_BYTES <= size; at += step) {
        uint64_t w[HASH_BYTES / 8];
        memcpy(w, p + at, sizeof w);
        for (size_t i = 0; i < sizeof w / sizeof *w; i++) h = (h ^ w[i]) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    return h;
}
static void free_staging(void *arg) {
    vk_host_buffer_free(arg);
    free(arg);
}
void vk_tex_upload(vk_img *im) {
    uint64_t now = nvn_be_sub_fence();
    if (im->gpu_written || (im->uploaded && im->checked == now)) return;
    if (!im->mem || im->aspect != VK_IMAGE_ASPECT_COLOR_BIT || !mtl_pool_has((uint64_t)(uintptr_t)im->mem, im->size)) return;   // (the CPU fills no depth)
    im->checked = now;
    uint64_t hash = content_hash(im->mem, im->size);
    if (im->uploaded && hash == im->hash) return;
    im->uploaded = true;
    im->hash = hash;
    int bw, bh, bpb = nvn_fmt_bpb(im->d.format, &bw, &bh);
    vk_hostbuf *staging = malloc(sizeof *staging);
    VkBufferImageCopy *region = calloc((size_t)im->levels * im->layers, sizeof *region);
    if (!staging || !region) VDIE("no memory");
    *staging = vk_host_buffer(im->size);   // (block-linear storage is never smaller than its rows packed)
    uint32_t n = 0;
    VkDeviceSize at = 0;
    for (unsigned level = 0; level < im->levels; level++) {
        VkExtent3D e = {at_least_1(im->w >> level), at_least_1(im->h >> level), at_least_1(im->depth >> level)};
        size_t pitch = (size_t)((e.width + (uint32_t)bw - 1) / (uint32_t)bw) * (size_t)bpb, rows = (e.height + (uint32_t)bh - 1) / (uint32_t)bh;
        for (unsigned layer = 0; layer < im->layers; layer++) {
            if (nvn_deswizzle(&im->d, level, layer, im->mem, staging->cpu + at, pitch)) RED_ONCE("texture format %#x cannot be read from its storage", im->d.format);
            region[n++] = (VkBufferImageCopy){at, 0, 0, {im->aspect, level, layer, 1}, {0, 0, 0}, e};
            at += pitch * rows * e.depth;
        }
    }
    vkCmdCopyBufferToImage(vk_pre(), staging->buf, im->img, VK_IMAGE_LAYOUT_GENERAL, n, region);
    vk_barrier_all(vk_pre());
    vk_after(free_staging, staging);
    free(region);
}

// ---------- Views ----------
static void narrow(uint32_t *base, uint32_t *count, uint32_t first, uint32_t n) {   // to n from first (0: all of them) of the *count there are
    *base = first < *count ? first : *count - 1;
    if (!n || n > *count - *base) n = *count - *base;
    *count = n;
}
static VkComponentMapping swizzle_of(const vk_img *im, const view_t *v) {   // a view's swizzle replaces the texture's
    VkComponentMapping m;
    vk_fmt(im->d.format, &m);
    const VkComponentSwizzle channel[8] = {VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE, m.r, m.g, m.b, m.a};   // in NVNtextureSwizzle's order
    if (v && v->set_swz) return (VkComponentMapping){channel[v->swz_r], channel[v->swz_g], channel[v->swz_b], channel[v->swz_a]};
    const uint8_t *s = im->d.swz;
    return im->d.swz_set ? (VkComponentMapping){channel[s[0] & 7], channel[s[1] & 7], channel[s[2] & 7], channel[s[3] & 7]} : m;
}
static bool view_type(const vk_img *im, vk_dim dim, uint32_t *layers, VkImageViewType *type) {
    bool volume = im->type == VK_IMAGE_TYPE_3D, cube = !volume && im->w == im->h && *layers >= 6;
    switch (dim) {
    case VK_DIM_2D: *type = VK_IMAGE_VIEW_TYPE_2D; *layers = 1; return !volume;
    case VK_DIM_2D_ARRAY: *type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; return !volume;
    case VK_DIM_CUBE: *type = VK_IMAGE_VIEW_TYPE_CUBE; *layers = 6; return cube;
    case VK_DIM_CUBE_ARRAY: *type = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; *layers -= *layers % 6; return cube;
    case VK_DIM_3D: *type = VK_IMAGE_VIEW_TYPE_3D; return volume;
    }
    return false;
}
VkImageView vk_tex_view(vk_img *im, const view_t *v, vk_use use, vk_dim dim) {
    vk_view_key key;
    memset(&key, 0, sizeof key);
    if (v) key.v = *v;
    key.use = (uint8_t)use;
    key.dim = (uint8_t)dim;
    for (int i = 0; i < im->nviews; i++)
        if (!memcmp(&im->views[i].key, &key, sizeof key)) return im->views[i].view;
    VkImageSubresourceRange r = {im->aspect, 0, im->levels, 0, im->type == VK_IMAGE_TYPE_3D && use == VK_USE_TARGET ? im->depth : im->layers};
    if (v && v->set_levels) narrow(&r.baseMipLevel, &r.levelCount, v->base_level, v->nlevels);
    if (v && v->set_layers) narrow(&r.baseArrayLayer, &r.layerCount, v->min_layer, v->nlayers);
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
    if (use != VK_USE_SAMPLED) r.levelCount = 1;
    if (use == VK_USE_TARGET) r.layerCount = 1;
    else if (!view_type(im, dim, &r.layerCount, &type) || (use == VK_USE_STORAGE && !(im->d.flags & NVN_TEXTURE_FLAGS_IMAGE))) {
        RED_ONCE("a texture of %u layers, target %d, cannot be used as the shader declares it (%d)", im->layers, im->d.target, (int)dim);
        return VK_NULL_HANDLE;
    }
    if (use == VK_USE_SAMPLED && r.aspectMask == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
        r.aspectMask = im->d.ds_mode ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
    VkFormat twin = srgb_twin(im->fmt);
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im->img, .viewType = type,
                                .format = v && v->set_format && twin && vk_fmt(v->format, NULL) == twin ? twin : im->fmt, .subresourceRange = r};
    if (use == VK_USE_SAMPLED) ci.components = swizzle_of(im, v);
    if (im->nviews == VK_MAX_VIEWS) VDIE("more than %d views of a texture", VK_MAX_VIEWS);
    VkImageView view;
    VK(vkCreateImageView(V.dev, &ci, NULL, &view));
    im->views[im->nviews].key = key;
    im->views[im->nviews++].view = view;
    return view;
}
VkImageView vk_empty_view(vk_dim dim) {
    static vk_img *zeros[2];
    bool volume = dim == VK_DIM_3D;
    vk_img **im = &zeros[volume];
    if (!*im) {
        *im = calloc(1, sizeof **im);
        if (!*im) VDIE("no memory");
        (*im)->d = (nvn_texdesc){.target = volume ? NVN_TEXTURE_TARGET_3D : NVN_TEXTURE_TARGET_CUBEMAP, .format = NVN_FORMAT_RGBA8, .width = 1, .height = 1, .depth = 1, .levels = 1};
        if (!make(*im)) VDIE("no image of zeros");
        VkClearColorValue zero = {{0}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdClearColorImage(vk_pre(), (*im)->img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        vk_barrier_all(vk_pre());
    }
    return vk_tex_view(*im, NULL, VK_USE_SAMPLED, dim);
}

// ---------- Copies between images and memory ----------
vk_place vk_place_of(const vk_img *im, unsigned level, unsigned layer, const NVNcopyRegion *r) {
    bool volume = im->type == VK_IMAGE_TYPE_3D;
    uint32_t slices = at_least_1((uint32_t)r->depth);
    VkImageAspectFlags aspect = im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : im->aspect;
    return (vk_place){{aspect, level, volume ? 0 : layer + (uint32_t)r->zoffset, volume ? 1 : slices},
                      {r->xoffset, r->yoffset, volume ? r->zoffset : 0},
                      {(uint32_t)r->width, (uint32_t)r->height, volume ? slices : 1}};
}
bool mtl_read_texels(const tex_t *t, unsigned level, unsigned layer, const NVNcopyRegion *r, uint8_t *dst, size_t row, size_t img) {
    const vk_img *im = vk_tex_drawn(t);
    if (!im) return false;
    int bw, bh, bpb = nvn_fmt_bpb(im->d.format, &bw, &bh);
    size_t width = (size_t)((r->width + bw - 1) / bw) * (size_t)bpb, height = (size_t)((r->height + bh - 1) / bh), slices = at_least_1((uint32_t)r->depth);
    vk_hostbuf packed = vk_host_buffer(width * height * slices);
    vk_place p = vk_place_of(im, level, layer, r);
    VkBufferImageCopy region = {0, 0, 0, p.sub, p.at, p.ext};
    vkCmdCopyImageToBuffer(vk_now_begin(), im->img, VK_IMAGE_LAYOUT_GENERAL, packed.buf, 1, &region);
    vk_now_end();
    for (size_t z = 0; z < slices; z++)
        for (size_t y = 0; y < height; y++) memcpy(dst + z * img + y * row, packed.cpu + (z * height + y) * width, width);
    vk_host_buffer_free(&packed);
    return true;
}

// ---------- The descriptor pools' entries ----------
enum { MAX_TEX_ID = 1 << 16, MAX_SAMP_ID = 1 << 12 };
static struct { tex_t t; view_t v; bool set; } g_tex[MAX_TEX_ID];
static struct { samp_par p; bool set; } g_samp[MAX_SAMP_ID];

void mtl_reg_tex(int id, const tex_t *t, const view_t *v) {
    if (id < 0 || id >= MAX_TEX_ID) { RED_ONCE("texture ID %d is past the %d kept", id, MAX_TEX_ID); return; }
    pthread_mutex_lock(&g_mu);
    g_tex[id].t = *t;
    g_tex[id].v = v ? *v : (view_t){0};
    g_tex[id].set = true;
    pthread_mutex_unlock(&g_mu);
}
void mtl_reg_samp(int id, const samp_par *p) {
    if (id < 0 || id >= MAX_SAMP_ID) { RED_ONCE("sampler ID %d is past the %d kept", id, MAX_SAMP_ID); return; }
    pthread_mutex_lock(&g_mu);
    g_samp[id].p = *p;
    g_samp[id].set = true;
    pthread_mutex_unlock(&g_mu);
}
bool vk_tex_by_id(uint32_t id, tex_t *t, view_t *v) {
    pthread_mutex_lock(&g_mu);
    bool set = id < MAX_TEX_ID && g_tex[id].set;
    if (set) { *t = g_tex[id].t; *v = g_tex[id].v; }
    pthread_mutex_unlock(&g_mu);
    return set;
}
bool vk_samp_by_id(uint32_t id, samp_par *p) {
    pthread_mutex_lock(&g_mu);
    bool set = id < MAX_SAMP_ID && g_samp[id].set;
    if (set) *p = g_samp[id].p;
    pthread_mutex_unlock(&g_mu);
    return set;
}
