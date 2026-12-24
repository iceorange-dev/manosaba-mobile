// Copies in GPU order, outside passes, each followed by a full barrier.
#include "vk.h"
#include "../core/uniforms.h"

static void copy_to_pool(VkBuffer from, VkDeviceSize at, uint64_t dst, uint64_t n) {
    VkBufferCopy r = {at, 0, n};
    VkBuffer to;
    if (!vk_addr(dst, n, &to, &r.dstOffset)) VDIE("a copy of %llu bytes to %#llx, outside the memory pools", (unsigned long long)n, (unsigned long long)dst);
    nvn_be_pass_end();
    vkCmdCopyBuffer(vk_cb(), from, to, 1, &r);
    vk_barrier_all(vk_cb());
}
void nvn_be_copy_b2b(uint64_t src, uint64_t dst, uint64_t n) {
    if (!n) return;
    VkBuffer from;
    VkDeviceSize at;
    if (!vk_addr(src, n, &from, &at)) VDIE("a copy of %llu bytes from %#llx, outside the memory pools", (unsigned long long)n, (unsigned long long)src);
    copy_to_pool(from, at, dst, n);
    un_copied((const void *)(uintptr_t)src, dst, n);
}
void nvn_be_update_ub(const void *data, uint64_t dst, uint64_t n) {
    if (un_update(dst, data, n)) return;
    uint8_t *cpu;
    VkDeviceSize at = vk_arena(n, &cpu);
    memcpy(cpu, data, n);
    copy_to_pool(vk_arena_buffer(), at, dst, n);
    un_copied(cpu, dst, n);
}

static unsigned level_of(const view_t *v, bool has) { return has && v->set_levels ? v->base_level : 0; }
static unsigned layer_of(const view_t *v, bool has) { return has && v->set_layers ? v->min_layer : 0; }
static void copy_texture(const p_copy_b2t *c, bool to_texture) {
    vk_img *im = vk_tex(c->tex);
    if (!im) return;
    int bw, bh, bpb = nvn_fmt_bpb(c->tex->d.format, &bw, &bh);
    VkDeviceSize row = S.row_stride ? (VkDeviceSize)S.row_stride : (VkDeviceSize)((c->r.width + bw - 1) / bw * bpb);
    VkDeviceSize image = S.image_stride ? (VkDeviceSize)S.image_stride : row * (VkDeviceSize)((c->r.height + bh - 1) / bh);
    vk_place p = vk_place_of(im, level_of(&c->view, c->has_view), layer_of(&c->view, c->has_view), &c->r);
    VkBufferImageCopy r = {0, (uint32_t)row / (uint32_t)bpb * (uint32_t)bw, (uint32_t)(image / row) * (uint32_t)bh, p.sub, p.at, p.ext};
    VkBuffer buf;
    if (!vk_addr(c->src, image * (c->r.depth > 0 ? (VkDeviceSize)c->r.depth : 1), &buf, &r.bufferOffset)) {
        RED_ONCE("a copy between a texture and memory outside the pools: left out");
        return;
    }
    nvn_be_pass_end();
    vk_tex_upload(im);
    if (to_texture) vkCmdCopyBufferToImage(vk_cb(), buf, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    else vkCmdCopyImageToBuffer(vk_cb(), im->img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &r);
    vk_barrier_all(vk_cb());
    im->gpu_written |= to_texture;
}
void nvn_be_copy_b2t(const p_copy_b2t *c) { copy_texture(c, true); }
void nvn_be_copy_t2b(const p_copy_b2t *c) { copy_texture(c, false); }
void nvn_be_copy_t2t(const p_copy_t2t *c) {
    vk_img *from = vk_tex(c->src), *to = vk_tex(c->dst);
    if (!from || !to) return;
    if (c->sr.width != c->dr.width || c->sr.height != c->dr.height || from->fmt != to->fmt || c->flags & (NVN_COPY_FLAGS_MIRROR_X_BIT | NVN_COPY_FLAGS_MIRROR_Y_BIT)) {
        RED_ONCE("a texture copy that scales, mirrors or converts (%dx%d of %#x to %dx%d of %#x): left out", c->sr.width, c->sr.height, c->src->d.format, c->dr.width, c->dr.height,
                 c->dst->d.format);
        return;
    }
    vk_place s = vk_place_of(from, level_of(&c->sv, c->has_sv), layer_of(&c->sv, c->has_sv), &c->sr);
    vk_place d = vk_place_of(to, level_of(&c->dv, c->has_dv), layer_of(&c->dv, c->has_dv), &c->dr);
    VkImageCopy r = {s.sub, s.at, d.sub, d.at, s.ext};
    nvn_be_pass_end();
    vk_tex_upload(from);
    vk_tex_upload(to);
    vkCmdCopyImage(vk_cb(), from->img, VK_IMAGE_LAYOUT_GENERAL, to->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    vk_barrier_all(vk_cb());
    to->gpu_written = true;
}
