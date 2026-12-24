// Passes, pipelines, draws and dispatches. A draw begins the pass (dynamic rendering into R's targets, the clears waiting in R as its load actions);
// most state is dynamic and set at each draw. The viewport is flipped: NVN's clip space has y up, Vulkan's framebuffer y down.
#include "vk.h"
#include "../nvn_hmap.h"
#include "../../../host/config.h"
#include <stdio.h>
#include <unistd.h>

// ---------- The pass ----------
static struct { bool open; int n; VkFormat color[8], depth, stencil; uint32_t w, h; } P;

static uint32_t mip(uint32_t size, unsigned level) { return size >> level ? size >> level : 1; }
static bool attach(VkRenderingAttachmentInfo *a, const tex_t *t, const view_t *v, bool clear, VkClearValue value, vk_img **out) {
    *a = (VkRenderingAttachmentInfo){VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    vk_img *im = vk_tex(t);
    if (!im) return false;
    if (!clear) vk_tex_upload(im);
    im->gpu_written = true;
    a->imageView = vk_tex_view(im, v, VK_USE_TARGET, VK_DIM_2D);
    a->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    a->loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    a->storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a->clearValue = value;
    unsigned level = v && v->set_levels ? v->base_level : 0;
    if (mip(im->w, level) < P.w) P.w = mip(im->w, level);
    if (mip(im->h, level) < P.h) P.h = mip(im->h, level);
    *out = im;
    return true;
}
static bool pass_begin(void) {
    if (P.open) return true;
    VkRenderingAttachmentInfo color[8], depth, stencil;
    vk_img *im;
    memset(&P, 0, sizeof P);
    P.n = R.rt.n;
    P.w = P.h = UINT32_MAX;
    for (int i = 0; i < P.n; i++) {
        VkClearValue value;
        memcpy(value.color.float32, R.color[i], sizeof value.color.float32);
        if (attach(&color[i], R.rt.color[i], R.rt.has_cview[i] ? &R.rt.cview[i] : NULL, R.clear_color[i], value, &im)) P.color[i] = im->fmt;
    }
    if (attach(&depth, R.rt.depth, R.rt.has_dview ? &R.rt.dview : NULL, R.clear_depth, (VkClearValue){.depthStencil = {R.depth, R.stencil}}, &im)) {
        if (im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) P.depth = im->fmt;
        if (im->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) P.stencil = im->fmt;
        stencil = depth;
        stencil.loadOp = R.clear_stencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    }
    memset(R.clear_color, 0, sizeof R.clear_color);
    R.clear_depth = R.clear_stencil = false;
    if (P.w == UINT32_MAX) { RED_ONCE("a draw or clear without a render target: left out"); return false; }
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {P.w, P.h}}, .layerCount = 1, .colorAttachmentCount = (uint32_t)P.n, .pColorAttachments = color,
                          .pDepthAttachment = P.depth ? &depth : NULL, .pStencilAttachment = P.stencil ? &stencil : NULL};
    vkCmdBeginRendering(vk_cb(), &ri);
    P.open = true;
    return true;
}
bool nvn_be_pass_open(void) { return P.open; }
void nvn_be_pass_end(void) {
    bool waiting = R.clear_depth || R.clear_stencil;
    for (int i = 0; i < 8; i++) waiting |= R.clear_color[i];
    if (!P.open && (!waiting || !pass_begin())) return;
    vkCmdEndRendering(vk_cb());
    vk_barrier_all(vk_cb());
    P.open = false;
}
static VkRect2D scissor(void) {
    if (!R.has_scissor) return (VkRect2D){{0, 0}, {P.w, P.h}};
    const p_scissor *s = &R.scissor;
    int x0 = s->x < 0 ? 0 : s->x, y0 = s->y < 0 ? 0 : s->y, x1 = s->x + s->w, y1 = s->y + s->h;
    if (x1 > (int)P.w) x1 = (int)P.w;
    if (y1 > (int)P.h) y1 = (int)P.h;
    return (VkRect2D){{x0, y0}, {x1 > x0 ? (uint32_t)(x1 - x0) : 0, y1 > y0 ? (uint32_t)(y1 - y0) : 0}};
}
void nvn_be_clear_rect(const p_clear_color *color, const p_clear_ds *ds) {
    if (!pass_begin()) return;
    VkClearAttachment a;
    if (color) {
        if (color->mask != 0xf) RED_ONCE("a colour clear of channels %#x clears all four", color->mask);
        a = (VkClearAttachment){VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)color->index};
        memcpy(a.clearValue.color.float32, color->rgba, sizeof color->rgba);
    } else {
        a = (VkClearAttachment){(ds->depth_mask && P.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (ds->stencil_mask & 255 && P.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0), 0,
                                {.depthStencil = {ds->depth, (uint32_t)ds->stencil}}};
    }
    VkClearRect r = {scissor(), 0, 1};
    if (a.aspectMask && r.rect.extent.width && r.rect.extent.height) vkCmdClearAttachments(vk_cb(), 1, &a, 1, &r);
}

// ---------- Programs ----------
typedef struct { const vk_sh *sh[2]; int n; VkPipelineLayout layout; VkPipeline compute; } program;   // n 0: it cannot be drawn with
static program *program_of(uint64_t first, uint64_t second) {   // the vertex and pixel shaders' keys, or a compute shader's
    static nvn_hmap known = {.klen = 16};
    uint64_t key[2] = {first, second};
    program *g = nvn_hm_get(&known, key);
    if (g) return g->n ? g : NULL;
    if (!(g = calloc(1, sizeof *g))) VDIE("no memory");
    nvn_hm_put(&known, key, g);
    for (int i = 0; i < 2 && key[i]; i++)
        if (!(g->sh[i] = vk_shader(key[i]))) return NULL;
    g->n = second ? 2 : 1;
    g->layout = vk_layout(g->sh, g->n);
    return g;
}

// ---------- NVN's state in Vulkan's words ----------
static const uint8_t k_blend_op[8] = {[NVN_BLEND_EQUATION_SUB] = VK_BLEND_OP_SUBTRACT, [NVN_BLEND_EQUATION_REVERSE_SUB] = VK_BLEND_OP_REVERSE_SUBTRACT,
                                      [NVN_BLEND_EQUATION_MIN] = VK_BLEND_OP_MIN, [NVN_BLEND_EQUATION_MAX] = VK_BLEND_OP_MAX};
static const uint8_t k_blend_factor[128] = {
    [NVN_BLEND_FUNC_ZERO] = VK_BLEND_FACTOR_ZERO, [NVN_BLEND_FUNC_ONE] = VK_BLEND_FACTOR_ONE,
    [NVN_BLEND_FUNC_SRC_COLOR] = VK_BLEND_FACTOR_SRC_COLOR, [NVN_BLEND_FUNC_ONE_MINUS_SRC_COLOR] = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
    [NVN_BLEND_FUNC_SRC_ALPHA] = VK_BLEND_FACTOR_SRC_ALPHA, [NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA] = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
    [NVN_BLEND_FUNC_DST_ALPHA] = VK_BLEND_FACTOR_DST_ALPHA, [NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA] = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
    [NVN_BLEND_FUNC_DST_COLOR] = VK_BLEND_FACTOR_DST_COLOR, [NVN_BLEND_FUNC_ONE_MINUS_DST_COLOR] = VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
    [NVN_BLEND_FUNC_SRC_ALPHA_SATURATE] = VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,
    [NVN_BLEND_FUNC_SRC1_COLOR] = VK_BLEND_FACTOR_SRC1_COLOR, [NVN_BLEND_FUNC_ONE_MINUS_SRC1_COLOR] = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
    [NVN_BLEND_FUNC_SRC1_ALPHA] = VK_BLEND_FACTOR_SRC1_ALPHA, [NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA] = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA,
    [NVN_BLEND_FUNC_CONSTANT_COLOR] = VK_BLEND_FACTOR_CONSTANT_COLOR, [NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_COLOR] = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR,
    [NVN_BLEND_FUNC_CONSTANT_ALPHA] = VK_BLEND_FACTOR_CONSTANT_ALPHA, [NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_ALPHA] = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA};
static const uint8_t k_stencil_op[16] = {
    [NVN_STENCIL_OP_ZERO] = VK_STENCIL_OP_ZERO, [NVN_STENCIL_OP_REPLACE] = VK_STENCIL_OP_REPLACE, [NVN_STENCIL_OP_INCR] = VK_STENCIL_OP_INCREMENT_AND_CLAMP,
    [NVN_STENCIL_OP_DECR] = VK_STENCIL_OP_DECREMENT_AND_CLAMP, [NVN_STENCIL_OP_INVERT] = VK_STENCIL_OP_INVERT,
    [NVN_STENCIL_OP_INCR_WRAP] = VK_STENCIL_OP_INCREMENT_AND_WRAP, [NVN_STENCIL_OP_DECR_WRAP] = VK_STENCIL_OP_DECREMENT_AND_WRAP};
static const uint8_t k_cull[4] = {[NVN_FACE_FRONT] = VK_CULL_MODE_FRONT_BIT, [NVN_FACE_BACK] = VK_CULL_MODE_BACK_BIT, [NVN_FACE_FRONT_AND_BACK] = VK_CULL_MODE_FRONT_AND_BACK};
static bool topology(int prim, VkPrimitiveTopology *t) {   // what Unity draws with
    switch (prim) {
    case NVN_DRAW_PRIMITIVE_POINTS: *t = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; return true;
    case NVN_DRAW_PRIMITIVE_LINES: *t = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; return true;
    case NVN_DRAW_PRIMITIVE_LINE_STRIP: *t = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; return true;
    case NVN_DRAW_PRIMITIVE_TRIANGLES: case NVN_DRAW_PRIMITIVE_QUADS: *t = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; return true;   // quads: vk_quad_indices
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP: *t = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; return true;
    default: return false;
    }
}

// ---------- The pipeline cache, kept between launches ----------
static VkPipelineCache g_cache;
static VkPipelineCache cache(void) {
    if (g_cache) return g_cache;
    const char *path = dm_cfg()->pipeline_cache;
    FILE *f = path ? fopen(path, "rb") : NULL;
    void *data = NULL;
    size_t n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        rewind(f);
        if (size > 0 && (data = malloc((size_t)size))) n = fread(data, 1, (size_t)size, f);
        fclose(f);
    }
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = n, .pInitialData = data};   // (the driver ignores another driver's data)
    if (vkCreatePipelineCache(V.dev, &ci, NULL, &g_cache) != VK_SUCCESS) {
        ci.initialDataSize = 0;
        VK(vkCreatePipelineCache(V.dev, &ci, NULL, &g_cache));
    }
    free(data);
    return g_cache;
}
void vk_pipeline_cache_save(void) {
    static size_t saved;
    const char *path = dm_cfg()->pipeline_cache;
    size_t n = 0;
    if (!path || !g_cache || vkGetPipelineCacheData(V.dev, g_cache, &n, NULL) != VK_SUCCESS || n <= saved) return;
    void *data = malloc(n);
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = data && vkGetPipelineCacheData(V.dev, g_cache, &n, data) == VK_SUCCESS ? fopen(tmp, "wb") : NULL;
    bool ok = f && fwrite(data, 1, n, f) == n;
    if (f && fclose(f)) ok = false;
    if (ok && !rename(tmp, path)) saved = n; else VLOG("[red] the pipeline cache could not be saved to %s", path);
    free(data);
}

// ---------- Pipelines ----------
typedef struct {
    const program *g;
    VkFormat color[8], depth, stencil;
    int32_t n, topology, fill;
    uint32_t channels, blends, clamp;
    blend_st blend[8];
} pipe_key;
static const VkDynamicState k_dynamic[] = {
    VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
    VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
    VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
    VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_VERTEX_INPUT_EXT};
static VkPipelineShaderStageCreateInfo stage_of(const vk_sh *s, VkShaderStageFlagBits stage) {
    return (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = stage, .module = s->mod, .pName = "main"};
}
static VkPipelineColorBlendAttachmentState blend_of(const pipe_key *k, int i) {
    // Maxwell leaves a target the shader does not write untouched; Vulkan would leave it undefined
    bool written = k->g->n == 2 && k->g->sh[1]->outs >> i & 1;
    const blend_st *b = &k->blend[i];
    return (VkPipelineColorBlendAttachmentState){
        .blendEnable = written && k->blends >> i & 1, .colorWriteMask = written ? k->channels >> 4 * i & 0xf : 0,
        .srcColorBlendFactor = k_blend_factor[b->src_rgb], .dstColorBlendFactor = k_blend_factor[b->dst_rgb], .colorBlendOp = k_blend_op[b->eq_rgb],
        .srcAlphaBlendFactor = k_blend_factor[b->src_a], .dstAlphaBlendFactor = k_blend_factor[b->dst_a], .alphaBlendOp = k_blend_op[b->eq_a]};
}
static VkPipeline pipeline_make(const pipe_key *k) {
    const program *g = k->g;
    VkPipelineShaderStageCreateInfo stage[2] = {stage_of(g->sh[0], VK_SHADER_STAGE_VERTEX_BIT)};
    if (g->n == 2) stage[1] = stage_of(g->sh[1], VK_SHADER_STAGE_FRAGMENT_BIT);
    VkPipelineColorBlendAttachmentState blend[8];
    for (int i = 0; i < k->n; i++) blend[i] = blend_of(k, i);
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = (VkPrimitiveTopology)k->topology};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .depthClampEnable = k->clamp, .lineWidth = 1,
        .polygonMode = k->fill == NVN_POLYGON_MODE_POINT ? VK_POLYGON_MODE_POINT : k->fill == NVN_POLYGON_MODE_LINE ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = (uint32_t)k->n, .pAttachments = blend};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = sizeof k_dynamic / sizeof *k_dynamic, .pDynamicStates = k_dynamic};
    VkPipelineRenderingCreateInfo targets = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = (uint32_t)k->n, .pColorAttachmentFormats = k->color,
                                             .depthAttachmentFormat = k->depth, .stencilAttachmentFormat = k->stencil};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &targets, .stageCount = (uint32_t)g->n, .pStages = stage, .pInputAssemblyState = &ia,
                                       .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb,
                                       .pDynamicState = &dy, .layout = g->layout};
    VkPipeline p;
    VkResult r = vkCreateGraphicsPipelines(V.dev, cache(), 1, &ci, NULL, &p);
    if (r == VK_SUCCESS) return p;
    VLOG("[red] a pipeline was refused (%d): its draws are left out", (int)r);
    return VK_NULL_HANDLE;
}
static VkPipeline pipeline(const program *g, VkPrimitiveTopology topo) {
    static nvn_hmap known = {.klen = sizeof(pipe_key)};
    pipe_key k;
    memset(&k, 0, sizeof k);
    k.g = g;
    memcpy(k.color, P.color, sizeof k.color);
    k.depth = P.depth;
    k.stencil = P.stencil;
    k.n = P.n;
    k.topology = (int32_t)topo;
    k.fill = S.poly.mode;
    k.channels = S.chmask.mask;
    k.blends = S.color.blend_en;
    k.clamp = S.depth_clamp;
    for (int i = 0; i < P.n; i++)
        if (k.blends >> i & 1) k.blend[i] = S.blend[i];
    VkPipeline *p = nvn_hm_get(&known, &k);
    if (p) return *p;
    if (!(p = malloc(sizeof *p))) VDIE("no memory");
    *p = pipeline_make(&k);
    nvn_hm_put(&known, &k, p);
    return *p;
}

// ---------- Draws ----------
static void set_state(VkCommandBuffer cb) {
    VkViewport v = {0, (float)P.h, (float)P.w, -(float)P.h, S.depth_range[0], S.depth_range[1]};
    if (S.has_viewport) v = (VkViewport){S.viewport[0], S.viewport[1] + S.viewport[3], S.viewport[2], -S.viewport[3], S.depth_range[0], S.depth_range[1]};
    VkRect2D sc = scissor();
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdSetDepthBiasEnable(cb, (S.poly.offset_en & 4) != 0);   // (the bit for filled polygons)
    vkCmdSetDepthBias(cb, S.offset.units, S.offset.clamp, S.offset.factor);
    vkCmdSetBlendConstants(cb, S.blend_color);
    vkCmdSetCullMode(cb, k_cull[S.poly.cull]);
    vkCmdSetFrontFace(cb, S.poly.front == NVN_FRONT_FACE_CCW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);   // (the same way round: the viewport is flipped)
    vkCmdSetDepthTestEnable(cb, P.depth && S.ds.dt);
    vkCmdSetDepthWriteEnable(cb, P.depth && S.ds.dw);
    vkCmdSetDepthCompareOp(cb, vk_compare_op(S.ds.df));
    vkCmdSetStencilTestEnable(cb, P.stencil && S.ds.st);
    vkCmdSetStencilOp(cb, VK_STENCIL_FACE_FRONT_BIT, k_stencil_op[S.ds.fail_f], k_stencil_op[S.ds.zpass_f], k_stencil_op[S.ds.zfail_f], vk_compare_op(S.ds.sf_f));
    vkCmdSetStencilOp(cb, VK_STENCIL_FACE_BACK_BIT, k_stencil_op[S.ds.fail_b], k_stencil_op[S.ds.zpass_b], k_stencil_op[S.ds.zfail_b], vk_compare_op(S.ds.sf_b));
    for (int i = 0; i < 2; i++) {
        VkStencilFaceFlags face = i ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
        vkCmdSetStencilCompareMask(cb, face, S.stencil_read[i]);
        vkCmdSetStencilWriteMask(cb, face, S.stencil_write[i]);
        vkCmdSetStencilReference(cb, face, S.stencil_ref[i]);
    }
}
static bool set_vertices(VkCommandBuffer cb, const vk_sh *vs) {
    enum { UNBOUND = 16 };   // the binding of attributes nothing is bound to: zeros
    VkVertexInputAttributeDescription2EXT attr[32];
    VkVertexInputBindingDescription2EXT stream[UNBOUND + 1];
    uint32_t used = 0, n = 0;
    for (int i = 0; i < vs->nin; i++) {
        int loc = vs->in[i];
        const va_st *a = loc < S.nattr ? &S.attr[loc] : NULL;
        VkFormat f = a ? vk_fmt(a->fmt, NULL) : VK_FORMAT_UNDEFINED;
        bool bound = f && a->stream < UNBOUND && S.vbuf[a->stream].address;
        attr[i] = (VkVertexInputAttributeDescription2EXT){VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, .location = (uint32_t)loc,
            .binding = bound ? a->stream : UNBOUND, .format = bound ? f : VK_FORMAT_R32G32B32A32_SFLOAT, .offset = bound ? a->offset : 0};
        used |= 1u << attr[i].binding;
    }
    for (uint32_t s = 0; s <= UNBOUND; s++) {
        if (!(used >> s & 1)) continue;
        VkBuffer buf = vk_zero_buffer();
        VkDeviceSize at = 0;
        vs_st st = {0, 0};
        if (s < UNBOUND) {
            st = S.stream[s];
            if (!vk_addr(S.vbuf[s].address, 1, &buf, &at)) { RED_ONCE("a vertex buffer outside the memory pools: its draws are left out"); return false; }
        }
        if (st.divisor > 1) RED_ONCE("a vertex stream that advances every %u instances: read at each", st.divisor);
        stream[n++] = (VkVertexInputBindingDescription2EXT){VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, .binding = s, .stride = st.stride,
            .inputRate = st.divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX, .divisor = 1};
        vkCmdBindVertexBuffers(cb, s, 1, &buf, &at);
    }
    V.set_vertex_input(cb, n, stream, (uint32_t)vs->nin, attr);
    return true;
}
static void draw_arrays(VkCommandBuffer cb, const p_draw *d) {
    uint32_t instances = d->instances ? (uint32_t)d->instances : 1, count = (uint32_t)d->count, quads = count / 4;
    if (d->prim != NVN_DRAW_PRIMITIVE_QUADS) { vkCmdDraw(cb, count, instances, (uint32_t)d->first, (uint32_t)d->base_instance); return; }
    if (quads > VK_QUADS) { RED_ONCE("a draw of %u quads is cut at %d", quads, VK_QUADS); quads = VK_QUADS; }
    vkCmdBindIndexBuffer(cb, vk_quad_indices(), 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cb, 6 * quads, instances, 0, d->first, (uint32_t)d->base_instance);
}
static void draw_indexed(VkCommandBuffer cb, const p_draw_idx *d) {
    bool wide = d->itype == NVN_INDEX_TYPE_UNSIGNED_INT;
    VkBuffer buf;
    VkDeviceSize at;
    if (d->itype == NVN_INDEX_TYPE_UNSIGNED_BYTE || d->prim == NVN_DRAW_PRIMITIVE_QUADS || !vk_addr(d->ibuf, (uint64_t)d->count * (wide ? 4 : 2), &buf, &at)) {
        RED_ONCE("an indexed draw is left out: index type %d, primitive %d, indices at %#llx", d->itype, d->prim, (unsigned long long)d->ibuf);
        return;
    }
    vkCmdBindIndexBuffer(cb, buf, at, wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cb, (uint32_t)d->count, d->instances ? (uint32_t)d->instances : 1, 0, d->base_vertex, (uint32_t)d->base_instance);
}
void nvn_be_draw(const p_draw *arrays, const p_draw_idx *indexed) {
    vk_bind_init();
    VkPrimitiveTopology topo;
    int prim = arrays ? arrays->prim : indexed->prim;
    if (!topology(prim, &topo)) { RED_ONCE("primitive %d is not modelled: its draws are left out", prim); return; }
    const program *g = program_of(S.shader[STAGE_VERTEX], S.shader[STAGE_PIXEL]);
    if (!g || !pass_begin()) return;
    VkPipeline p = pipeline(g, topo);
    VkCommandBuffer cb = vk_cb();
    if (!p || !set_vertices(cb, g->sh[0]) || !vk_bind_resources(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, g->sh, g->n)) return;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    set_state(cb);
    if (arrays) draw_arrays(cb, arrays); else draw_indexed(cb, indexed);
}
void nvn_be_dispatch(const p_dispatch *d) {
    vk_bind_init();
    program *g = S.shader[STAGE_COMPUTE] ? program_of(S.shader[STAGE_COMPUTE], 0) : NULL;
    if (!g) { RED_ONCE("a dispatch without a compute shader: left out"); return; }
    if (!g->compute) {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = stage_of(g->sh[0], VK_SHADER_STAGE_COMPUTE_BIT), .layout = g->layout};
        VK(vkCreateComputePipelines(V.dev, cache(), 1, &ci, NULL, &g->compute));
    }
    nvn_be_pass_end();
    VkCommandBuffer cb = vk_cb();
    if (!vk_bind_resources(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, g->sh, 1)) return;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->compute);
    vkCmdDispatch(cb, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    vk_barrier_all(cb);
}
