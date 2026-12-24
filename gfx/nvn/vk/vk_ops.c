// Copies in GPU order, outside passes, each followed by a full barrier.
#include "vk.h"
#include "../core/uniforms.h"

static void copy_to_pool(VkBuffer from, VkDeviceSize at, uint64_t dst, uint64_t n) {
    VkBufferCopy r = {at, 0, n}; VkBuffer to;
    if (!vk_addr(dst, n, &to, &r.dstOffset)) VDIE("a copy of %llu bytes to %#llx, outside the memory pools", (unsigned long long)n, (unsigned long long)dst);
    nvn_be_pass_end(); vkCmdCopyBuffer(vk_cb(), from, to, 1, &r); vk_barrier_all(vk_cb());
}
void nvn_be_copy_b2b(uint64_t src, uint64_t dst, uint64_t n) {
    VkBuffer from; VkDeviceSize at; if (!n) return;
    if (!vk_addr(src, n, &from, &at)) VDIE("a copy of %llu bytes from %#llx, outside the memory pools", (unsigned long long)n, (unsigned long long)src);
    copy_to_pool(from, at, dst, n); un_copied((const void *)(uintptr_t)src, dst, n);
}
void nvn_be_update_ub(const void *data, uint64_t dst, uint64_t n) {
    if (un_update(dst, data, n)) return;
    uint8_t *cpu; VkDeviceSize at = vk_arena(n, &cpu); memcpy(cpu, data, n);
    copy_to_pool(vk_arena_buffer(), at, dst, n); un_copied(cpu, dst, n);
}

static void copy_texture(const p_copy_b2t *c, bool to_texture) {
    vk_img *im = vk_tex(c->tex); if (!im) return;
    int bw, bh, bytes = nvn_fmt_bpb(c->tex->d.format, &bw, &bh); vk_place p = vk_place_of(im, &c->view, c->has_view, &c->r);
    VkDeviceSize n = (VkDeviceSize)((c->r.width + bw - 1) / bw) * (VkDeviceSize)((c->r.height + bh - 1) / bh) * (VkDeviceSize)bytes * (p.ext.depth * p.sub.layerCount);
    VkBuffer buf; VkBufferImageCopy r = {0, 0, 0, p.sub, p.at, p.ext};
    if (!vk_addr(c->src, n, &buf, &r.bufferOffset)) { RED_ONCE("a copy between a texture and memory outside the pools: left out"); return; }
    nvn_be_pass_end(); vk_tex_upload(im);
    if (to_texture) { vkCmdCopyBufferToImage(vk_cb(), buf, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); im->drawn = true; }
    else vkCmdCopyImageToBuffer(vk_cb(), im->img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &r);
    vk_barrier_all(vk_cb());
}
void nvn_be_copy_b2t(const p_copy_b2t *c) { copy_texture(c, true); }
void nvn_be_copy_t2b(const p_copy_b2t *c) { copy_texture(c, false); }
void nvn_be_copy_t2t(const p_copy_t2t *c) {
    vk_img *from = vk_tex(c->src), *to = vk_tex(c->dst); if (!from || !to) return;
    if (c->sr.width != c->dr.width || c->sr.height != c->dr.height || from->fmt != to->fmt) {
        RED_ONCE("a texture copy that scales or converts (%dx%d of %#x to %dx%d of %#x): left out", c->sr.width, c->sr.height, (unsigned)c->src->d.format, c->dr.width, c->dr.height,
                 (unsigned)c->dst->d.format); return;
    }
    vk_place s = vk_place_of(from, &c->sv, c->has_sv, &c->sr), d = vk_place_of(to, &c->dv, c->has_dv, &c->dr);
    VkImageCopy r = {s.sub, s.at, d.sub, d.at, s.ext};
    nvn_be_pass_end(); vk_tex_upload(from); vk_tex_upload(to);
    vkCmdCopyImage(vk_cb(), from->img, VK_IMAGE_LAYOUT_GENERAL, to->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    vk_barrier_all(vk_cb()); to->drawn = true;
}
