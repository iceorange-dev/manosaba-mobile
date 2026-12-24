// Render passes and what they draw. A pass opens at the first draw into the targets set (R) and takes the clears waiting there as load actions
#include "mtl.h"
#include "../../../host/game.h"
#include "../nvn_depth_clear.h"

static struct { id<MTLRenderCommandEncoder> enc; pass_formats formats; NSUInteger width, height; } g_pass;

// ---------- The pass ----------
static bool attach(MTLRenderPassAttachmentDescriptor *a, const tex_t *t, const view_t *v, bool has_view, bool clear) {
    id<MTLTexture> m = texture_of(t, clear ? TEX_DRAW_CLEARED : TEX_DRAW); if (!m) return false;
    MTLPixelFormat f = texture_view_format(t, v, has_view);
    a.texture = f == m.pixelFormat ? m : [m newTextureViewWithPixelFormat:f];
    a.level = has_view && v->set_levels ? v->base_level : 0; NSUInteger layer = has_view && v->set_layers ? v->min_layer : 0;
    if (m.textureType == MTLTextureType3D) a.depthPlane = layer; else a.slice = layer;
    a.loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
    a.storeAction = m.storageMode == MTLStorageModeMemoryless ? MTLStoreActionDontCare : MTLStoreActionStore;
    g_pass.width = MIN(g_pass.width, MAX(m.width >> a.level, 1u)); g_pass.height = MIN(g_pass.height, MAX(m.height >> a.level, 1u));
    g_pass.formats.samples = (uint32_t)m.sampleCount;
    return true;
}
static bool has_stencil(MTLPixelFormat f) { return f == MTLPixelFormatDepth32Float_Stencil8 || f == MTLPixelFormatStencil8; }

static void attach_depth(MTLRenderPassDescriptor *d) {
    MTLPixelFormat f = texture_view_format(R.rt.depth, &R.rt.dview, R.rt.has_dview); bool stencil = has_stencil(f), depth = f != MTLPixelFormatStencil8;
    bool cleared = (!depth || R.clear_depth) && (!stencil || R.clear_stencil);   // (all of it: nothing of what it held is needed)
    MTLRenderPassAttachmentDescriptor *first = depth ? (MTLRenderPassAttachmentDescriptor *)d.depthAttachment : d.stencilAttachment;
    if (!attach(first, R.rt.depth, &R.rt.dview, R.rt.has_dview, cleared)) return;
    if (depth) {
        d.depthAttachment.loadAction = R.clear_depth ? MTLLoadActionClear : MTLLoadActionLoad; g_pass.formats.depth = f;
        d.depthAttachment.clearDepth = f == MTLPixelFormatDepth16Unorm ? nvn_depth16_clear_value(R.depth) : R.depth;
    }
    if (!stencil) return;
    MTLRenderPassStencilAttachmentDescriptor *s = d.stencilAttachment; g_pass.formats.stencil = f;
    s.texture = first.texture; s.level = first.level; s.slice = first.slice; s.storeAction = first.storeAction;
    s.loadAction = R.clear_stencil ? MTLLoadActionClear : MTLLoadActionLoad; s.clearStencil = R.stencil;
}

static bool pass_begin(void) {
    if (g_pass.enc) return true;
    if (!R.set) { RED_ONCE("a draw before any render target is set"); return false; }
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor renderPassDescriptor];
    g_pass.formats = (pass_formats){.samples = 1}; g_pass.width = g_pass.height = NSUIntegerMax;
    for (int i = 0; i < R.rt.n; i++) {
        MTLRenderPassColorAttachmentDescriptor *c = d.colorAttachments[i];
        if (!R.rt.color[i] || !attach(c, R.rt.color[i], &R.rt.cview[i], R.rt.has_cview[i], R.clear_color[i])) continue;
        c.clearColor = MTLClearColorMake(R.color[i][0], R.color[i][1], R.color[i][2], R.color[i][3]); g_pass.formats.color[i] = c.texture.pixelFormat;
    }
    if (R.rt.depth) attach_depth(d);
    memset(R.clear_color, 0, sizeof R.clear_color); R.clear_depth = R.clear_stencil = false;
    if (g_pass.width == NSUIntegerMax) { RED_ONCE("a render pass without a usable target"); return false; }
    sub_blit_end();
    g_pass.enc = [sub_commands() renderCommandEncoderWithDescriptor:d];
    return true;
}
bool nvn_be_pass_open(void) { return g_pass.enc != nil; }
void pass_end(void) {
    bool waiting = R.clear_depth || R.clear_stencil; for (int i = 0; i < 8; i++) waiting |= R.clear_color[i];
    if (!g_pass.enc && waiting) pass_begin();   // clears nothing was drawn over
    [g_pass.enc endEncoding]; g_pass.enc = nil;
}
void nvn_be_pass_end(void) { pass_end(); }

// ---------- What shaders read ----------
typedef struct {
    enum { TO_RENDER, TO_COMPUTE } kind; int stage;
    union { __unsafe_unretained id<MTLRenderCommandEncoder> render; __unsafe_unretained id<MTLComputeCommandEncoder> compute; };
} target;

static void use(const target *to, id<MTLResource> r, MTLResourceUsage usage) {
    switch (to->kind) {
    case TO_RENDER: [to->render useResource:r usage:usage stages:to->stage == STAGE_VERTEX ? MTLRenderStageVertex : MTLRenderStageFragment]; break;
    case TO_COMPUTE: [to->compute useResource:r usage:usage]; break;
    }
}
// A handle holds a texture's descriptor in bits 0-19 and a sampler's from bit 20 on; 0: nothing bound
static int texture_id(uint64_t handle) { return handle & 0xfffff; }
static int sampler_id(uint64_t handle) { return (int)(handle >> 20); }

static id<MTLBuffer> support_buffer(void) {   // the translator's: resolution scales, all 1
    static id<MTLBuffer> b; if (b) return b;
    b = [g_dev newBufferWithLength:64 << 10 options:MTLResourceStorageModeShared]; enum { SCALES = 73, SCALE_X = 192, SCALE_Y = 1392 };
    for (int i = 0; i < SCALES; i++) { *(float *)((uint8_t *)b.contents + SCALE_X + 16 * i) = 1; *(float *)((uint8_t *)b.contents + SCALE_Y + 16 * i) = 1; }
    return b;
}
static uint64_t uniform_data(const target *to, const p_bind_buf *b) {
    size_t n = MIN(b->addr ? b->size : 0, (uint64_t)65536); arena_mem m = arena(MAX(n, (size_t)4096));
    if (n) un_read(b->addr, n, m.cpu);
    if (n < 4096) memset(m.cpu + n, 0, 4096 - n);   // reads past a binding give zeros
    use(to, m.buf, MTLResourceUsageRead); return m.gpu;
}
static uint64_t driver_bank(const target *to) {   // the bank shaders look bindless handles up in: each slot's texture and sampler handle
    enum { BANK = 0xA00 }; arena_mem m = arena(BANK); memset(m.cpu, 0, BANK);
    for (int i = 0; i < dm_game.nvn_c2.ntex; i++) memcpy(m.cpu + dm_game.nvn_c2.tex + 8 * i, &S.tex[to->stage][i], 4);
    for (int i = 0; i < dm_game.nvn_c2.nsamp; i++) memcpy(m.cpu + dm_game.nvn_c2.samp + 8 * i, &S.samp[to->stage][i], 4);
    use(to, m.buf, MTLResourceUsageRead); return m.gpu;
}
static uint64_t storage_data(const target *to, const p_bind_buf *b, bool writes) {
    NSUInteger off; id<MTLBuffer> buf = b->addr ? memory_buffer(b->addr, MAX(b->size, 1u), &off) : nil; if (!buf) return support_buffer().gpuAddress;
    use(to, buf, writes ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead); return buf.gpuAddress + off;
}
static uint64_t argument(const target *to, const Shader *sh, const shader_binding *b) {
    int st = to->stage;
    switch (b->kind) {
    case BIND_UNIFORM: return uniform_data(to, &S.ubo[st][b->slot & 15]);
    case BIND_STORAGE: return storage_data(to, &S.ssbo[st][b->slot & 15], b->writes);
    case BIND_SAMPLER: return sampler_bound(sampler_id(S.samp[st][b->slot & 127])).gpuResourceID._impl;
    case BIND_TEXTURE: { id<MTLTexture> t = texture_bound(texture_id(S.tex[st][b->slot & 127]), b->type); use(to, t, MTLResourceUsageRead); return t.gpuResourceID._impl; }
    case BIND_IMAGE: { id<MTLTexture> t = texture_bound(texture_id(S.img[st][b->slot & 31]), b->type); use(to, t, MTLResourceUsageRead | MTLResourceUsageWrite); return t.gpuResourceID._impl; }
    case BIND_CONSTANTS: use(to, sh->constants, MTLResourceUsageRead); return sh->constants.gpuAddress;
    case BIND_SUPPORT: use(to, support_buffer(), MTLResourceUsageRead); return support_buffer().gpuAddress;
    case BIND_DRIVER: return driver_bank(to);
    }
}
static void bind_arguments(const target *to, const Shader *sh) {   // the shader's argument buffer, buffer 0
    if (!sh || !sh->nargs) return;
    arena_mem m = arena(8 * (size_t)sh->nargs); uint64_t *slots = (uint64_t *)m.cpu; memset(slots, 0, 8 * (size_t)sh->nargs);
    for (int i = 0; i < sh->nbind; i++) slots[sh->bind[i].arg] = argument(to, sh, &sh->bind[i]);
    switch (to->kind) {
    case TO_RENDER: if (to->stage == STAGE_VERTEX) [to->render setVertexBuffer:m.buf offset:m.off atIndex:0]; else [to->render setFragmentBuffer:m.buf offset:m.off atIndex:0]; break;
    case TO_COMPUTE: [to->compute setBuffer:m.buf offset:m.off atIndex:0]; break;
    }
}

// ---------- Draws ----------
static bool set_scissor(id<MTLRenderCommandEncoder> e) {   // false: nothing left to draw
    MTLScissorRect full = {0, 0, g_pass.width, g_pass.height}; const p_scissor *s = &R.scissor;
    if (!R.has_scissor) { [e setScissorRect:full]; return true; }
    long x0 = MAX(s->x, 0), y0 = MAX(s->y, 0), x1 = MIN((long)s->x + s->w, (long)full.width), y1 = MIN((long)s->y + s->h, (long)full.height);
    if (x1 <= x0 || y1 <= y0) return false;
    [e setScissorRect:(MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0)}]; return true;
}
static void set_raster_state(id<MTLRenderCommandEncoder> e) {
    const p_scissor v = S.has_viewport ? S.viewport : (p_scissor){0, 0, (int)g_pass.width, (int)g_pass.height};
    [e setViewport:(MTLViewport){v.x, v.y, v.w, v.h, S.depth_range[0], S.depth_range[1]}];
    [e setCullMode:S.poly.cull == NVN_FACE_FRONT ? MTLCullModeFront : S.poly.cull == NVN_FACE_BACK ? MTLCullModeBack : MTLCullModeNone];
    [e setFrontFacingWinding:S.poly.front == NVN_FRONT_FACE_CCW ? MTLWindingCounterClockwise : MTLWindingClockwise];
    [e setTriangleFillMode:S.poly.mode == NVN_POLYGON_MODE_LINE ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
    bool offset = S.poly.offset_en & 4; [e setDepthBias:offset ? S.offset.units : 0 slopeScale:offset ? S.offset.factor : 0 clamp:offset ? S.offset.clamp : 0];
    [e setDepthClipMode:S.depth_clamp ? MTLDepthClipModeClamp : MTLDepthClipModeClip];
    [e setStencilFrontReferenceValue:S.stencil_ref[0] backReferenceValue:S.stencil_ref[1]];
}
static void set_vertex_buffers(id<MTLRenderCommandEncoder> e) {
    static const float zeros[4]; [e setVertexBytes:zeros length:sizeof zeros atIndex:30];   // pipeline.m ZERO_STREAM
    for (NSUInteger i = 0; i < 14; i++) {
        NSUInteger off; id<MTLBuffer> b = S.vbuf[i].address ? memory_buffer(S.vbuf[i].address, 1, &off) : nil;
        if (b) [e setVertexBuffer:b offset:off atIndex:16 + i];
    }
}
static bool primitive_of(int nvn, MTLPrimitiveType *out) {
    switch ((NVNdrawPrimitive)nvn) {
    case NVN_DRAW_PRIMITIVE_POINTS: *out = MTLPrimitiveTypePoint; return true;
    case NVN_DRAW_PRIMITIVE_LINES: *out = MTLPrimitiveTypeLine; return true;
    case NVN_DRAW_PRIMITIVE_LINE_STRIP: *out = MTLPrimitiveTypeLineStrip; return true;
    case NVN_DRAW_PRIMITIVE_TRIANGLES: case NVN_DRAW_PRIMITIVE_QUADS: *out = MTLPrimitiveTypeTriangle; return true;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP: *out = MTLPrimitiveTypeTriangleStrip; return true;
    case NVN_DRAW_PRIMITIVE_LINE_LOOP: case NVN_DRAW_PRIMITIVE_TRIANGLE_FAN: case NVN_DRAW_PRIMITIVE_QUAD_STRIP: case NVN_DRAW_PRIMITIVE_POLYGON:
    case NVN_DRAW_PRIMITIVE_LINES_ADJACENCY: case NVN_DRAW_PRIMITIVE_LINE_STRIP_ADJACENCY: case NVN_DRAW_PRIMITIVE_TRIANGLES_ADJACENCY:
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP_ADJACENCY: case NVN_DRAW_PRIMITIVE_PATCHES: case NVN_DRAW_PRIMITIVE_LARGE: break;
    }
    RED_ONCE("primitive type %d is not modelled", nvn); return false;
}
static id<MTLBuffer> quad_indices(void) {   // 0 1 2 0 2 3 for each four vertices
    enum { QUADS = 65536 }; static id<MTLBuffer> b; if (b) return b;
    b = [g_dev newBufferWithLength:QUADS * 6 * 4 options:MTLResourceStorageModeShared]; uint32_t *to = b.contents;
    for (uint32_t q = 0; q < QUADS; q++) { const uint32_t v = 4 * q, six[6] = {v, v + 1, v + 2, v, v + 2, v + 3}; memcpy(to + 6 * q, six, sizeof six); }
    return b;
}
static void draw_arrays(id<MTLRenderCommandEncoder> e, MTLPrimitiveType type, const p_draw *d) {
    NSUInteger instances = d->instances ? (NSUInteger)d->instances : 1, first = (NSUInteger)d->base_instance;
    if (d->prim == NVN_DRAW_PRIMITIVE_QUADS)
        [e drawIndexedPrimitives:type indexCount:(NSUInteger)(d->count / 4) * 6 indexType:MTLIndexTypeUInt32 indexBuffer:quad_indices() indexBufferOffset:0
                   instanceCount:instances baseVertex:d->first baseInstance:first];
    else [e drawPrimitives:type vertexStart:(NSUInteger)d->first vertexCount:(NSUInteger)d->count instanceCount:instances baseInstance:first];
}
static void draw_indexed(id<MTLRenderCommandEncoder> e, MTLPrimitiveType type, const p_draw_idx *d) {
    if (d->prim == NVN_DRAW_PRIMITIVE_QUADS) { RED_ONCE("indexed quads are not modelled"); return; }
    NSUInteger instances = d->instances ? (NSUInteger)d->instances : 1, count = (NSUInteger)d->count, off = 0; id<MTLBuffer> b;
    MTLIndexType index = d->itype == NVN_INDEX_TYPE_UNSIGNED_INT ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
    if (d->itype == NVN_INDEX_TYPE_UNSIGNED_BYTE) {   // Metal has no 8-bit indices
        arena_mem m = arena(2 * count); const uint8_t *from = (const uint8_t *)(uintptr_t)d->ibuf; uint16_t *to = (uint16_t *)m.cpu; b = m.buf; off = m.off;
        for (NSUInteger i = 0; i < count; i++) to[i] = from[i];
    } else b = memory_buffer(d->ibuf, 1, &off);
    if (b) [e drawIndexedPrimitives:type indexCount:count indexType:index indexBuffer:b indexBufferOffset:off instanceCount:instances baseVertex:d->base_vertex baseInstance:(NSUInteger)d->base_instance];
}
void nvn_be_draw(const p_draw *arrays, const p_draw_idx *indexed) { @autoreleasepool {
    MTLPrimitiveType type; int count = arrays ? arrays->count : indexed->count;
    if (count <= 0 || S.poly.cull == NVN_FACE_FRONT_AND_BACK || !primitive_of(arrays ? arrays->prim : indexed->prim, &type)) return;
    Shader *vs = shader_get(S.shader[STAGE_VERTEX]), *ps = shader_get(S.shader[STAGE_PIXEL]);
    if (!vs || !pass_begin()) return;
    id<MTLRenderCommandEncoder> e = g_pass.enc; id<MTLRenderPipelineState> p = pipeline_get(&g_pass.formats);
    if (!p || !set_scissor(e)) return;
    [e setRenderPipelineState:p]; [e setDepthStencilState:depth_stencil_get(&g_pass.formats)];
    set_raster_state(e); set_vertex_buffers(e);
    bind_arguments(&(target){.kind = TO_RENDER, .stage = STAGE_VERTEX, .render = e}, vs);
    bind_arguments(&(target){.kind = TO_RENDER, .stage = STAGE_PIXEL, .render = e}, ps);
    if (arrays) draw_arrays(e, type, arrays); else draw_indexed(e, type, indexed);
} }

void nvn_be_dispatch(const p_dispatch *d) { @autoreleasepool {
    static NSMutableDictionary<NSString *, id<MTLComputePipelineState>> *made; if (!made) made = [NSMutableDictionary dictionary];
    Shader *sh = shader_get(S.shader[STAGE_COMPUTE]); if (!sh) return;
    NSError *err = nil; id<MTLComputePipelineState> p = made[sh->key];
    if (!p) { p = [g_dev newComputePipelineStateWithFunction:sh->fn error:&err]; if (!p) { RED_ONCE("compute shader %s: %s", sh->key.UTF8String, err.localizedDescription.UTF8String); return; } made[sh->key] = p; }
    pass_end(); sub_blit_end();
    id<MTLComputeCommandEncoder> e = [sub_commands() computeCommandEncoder]; [e setComputePipelineState:p];
    bind_arguments(&(target){.kind = TO_COMPUTE, .stage = STAGE_COMPUTE, .compute = e}, sh);
    [e dispatchThreadgroups:MTLSizeMake((NSUInteger)d->x, (NSUInteger)d->y, (NSUInteger)d->z) threadsPerThreadgroup:sh->group]; [e endEncoding];
} }

// ---------- Clears of part of a target: a triangle over the scissor ----------
static id<MTLRenderPipelineState> clear_pipeline(int target_, uint32_t channels) {   // target_ -1: no colour
    static NSMutableDictionary<NSData *, id<MTLRenderPipelineState>> *made; if (!made) made = [NSMutableDictionary dictionary];
    struct { pass_formats f; int target_; uint32_t channels; } k; memset(&k, 0, sizeof k); k.f = g_pass.formats; k.target_ = target_; k.channels = channels;
    NSData *key = [NSData dataWithBytes:&k length:sizeof k]; if (made[key]) return made[key];
    NSString *src = [NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "vertex float4 vs(uint i [[vertex_id]], constant float &z [[buffer(0)]]) { return float4(float2((i << 1) & 2, i & 2) * 2 - 1, z, 1); }\n"
        "struct O { float4 c [[color(%d)]]; }; fragment O fs(constant float4 &c [[buffer(0)]]) { return {c}; }\n", MAX(target_, 0)];
    NSError *e = nil; id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&e];
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vs"]; d.fragmentFunction = target_ < 0 ? nil : [lib newFunctionWithName:@"fs"];
    d.rasterSampleCount = k.f.samples;
    d.depthAttachmentPixelFormat = k.f.depth; d.stencilAttachmentPixelFormat = k.f.stencil;
    for (int i = 0; i < 8; i++) { d.colorAttachments[i].pixelFormat = k.f.color[i]; d.colorAttachments[i].writeMask = MTLColorWriteMaskNone; }
    if (target_ >= 0) d.colorAttachments[target_].writeMask = (channels & 1 ? MTLColorWriteMaskRed : 0) | (channels & 2 ? MTLColorWriteMaskGreen : 0) | (channels & 4 ? MTLColorWriteMaskBlue : 0) | (channels & 8 ? MTLColorWriteMaskAlpha : 0);
    id<MTLRenderPipelineState> p = [g_dev newRenderPipelineStateWithDescriptor:d error:&e];
    if (!p) RED_ONCE("partial clear: %s", e.localizedDescription.UTF8String); else made[key] = p;
    return p;
}
static id<MTLDepthStencilState> clear_state(const p_clear_ds *ds) {
    MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new]; d.depthWriteEnabled = ds && ds->depth_mask;
    if (ds && ds->stencil_mask) {
        MTLStencilDescriptor *s = [MTLStencilDescriptor new]; s.writeMask = (uint32_t)ds->stencil_mask;
        s.depthStencilPassOperation = MTLStencilOperationReplace;
        d.frontFaceStencil = d.backFaceStencil = s;
    }
    return [g_dev newDepthStencilStateWithDescriptor:d];
}
void nvn_be_clear_rect(const p_clear_color *color, const p_clear_ds *ds) { @autoreleasepool {
    if (!pass_begin()) return;
    id<MTLRenderCommandEncoder> e = g_pass.enc; id<MTLRenderPipelineState> p = clear_pipeline(color ? color->index : -1, color ? (uint32_t)color->mask : 0);
    float z = ds ? ds->depth : 0;
    if (!p || !set_scissor(e)) return;
    [e setRenderPipelineState:p]; [e setDepthStencilState:clear_state(ds)]; [e setStencilReferenceValue:ds ? (uint32_t)ds->stencil : 0];
    [e setViewport:(MTLViewport){0, 0, (double)g_pass.width, (double)g_pass.height, 0, 1}]; [e setCullMode:MTLCullModeNone];
    [e setTriangleFillMode:MTLTriangleFillModeFill];
    [e setDepthBias:0 slopeScale:0 clamp:0]; [e setDepthClipMode:MTLDepthClipModeClamp];
    [e setVertexBytes:&z length:sizeof z atIndex:0]; if (color) [e setFragmentBytes:color->rgba length:sizeof color->rgba atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
} }
