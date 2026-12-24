// Part of hle_nvn.c: every object but textures, command buffers and windows. An object lives in the memory the game gave it (nvn_obj.h)
#define SETTER(name, H, T, field, V) NVN(name, void, H *o, V v) { ((T *)o)->field = v; }
#define GETTER(name, R, H, T, field) NVN(name, R, const H *o) { return (R)((const T *)o)->field; }
#define FINALIZER(name, H) NVN(name, void, H *o) { *(uint32_t *)o = 0; }   // the magic, each object's first word
#define ON(x) (((x) & 0xff) != 0)                                          // a boolean argument: the game leaves the bits above 8 as they are

// ---------- Device ----------
NVN(nvnDeviceBuilderSetDefaults, void, NVNdeviceBuilder *b) { *(dev_builder_t *)b = (dev_builder_t){0}; }
SETTER(nvnDeviceBuilderSetFlags, NVNdeviceBuilder, dev_builder_t, flags, int)
NVN(nvnDeviceInitialize, NVNboolean, NVNdevice *d, const NVNdeviceBuilder *b) {
    *(dev_t_ *)d = (dev_t_){.magic = MAGIC('D', 'E', 'V', 0), .flags = ((const dev_builder_t *)b)->flags}; mtl_init(); return 1;
}
FINALIZER(nvnDeviceFinalize, NVNdevice)
NVN(nvnDeviceGetProcAddress, PFNNVNGENERICFUNCPTRPROC, const NVNdevice *d, const char *name) {
    (void)d; return (PFNNVNGENERICFUNCPTRPROC)h_nvnBootstrapLoader(name);
}
// Measured on Tegra X1 (nnheaders nvn_DeviceConstantsNX.h: nvnDeviceGetInteger asked item by item); the last, 0x5F, is the sampler pool's limit, unverified
static const int k_device_info[] = {
    [0x02] = 14, 65536, 256, 8, 16, 4, 16, 32, 16, 4, 4, 4, 16, 32, 32, 256, 256, 4, 8, 512, 256, 2, 256, 4096, 131072, 16, 1536, 1024, 64, 1536, 65535, 65535, 65535, 8,
    1048576, 4096, 16, 4096, 1, 1, 1, 262144, 15, 2048, 1, 1, 14, 5, 1, 8, 8, 4, 32, 128, 32, 128, 65536, 1, 4, 16384, 134217728, 2048, 16384, 16384, 1, 1, 1, 1, 5, 1, 1, 1, 1,
    1, 1, 16, 1024, 32, 4096, 65536, 65536, 256, 16384, 262144, 4096, 1, 4, 2, 0, 4096, 16384, 4096, 128, 4096,
};
_Static_assert(sizeof k_device_info / sizeof *k_device_info == 0x60, "one value for each item");
NVN(nvnDeviceGetInteger, void, const NVNdevice *d, NVNdeviceInfo what, int *out) {
    (void)d; unsigned w = (unsigned)what;
    *out = w == 0 ? dm_game.nvn_api_major : w == 1 ? dm_game.nvn_api_minor : w < 0x60 ? k_device_info[w] : 0;
    if (w >= 0x60) LOG("[red] nvnDeviceGetInteger: item %#x is not known, 0", w);
}
NVN(nvnDeviceRegisterFastClearColor, NVNboolean, NVNdevice *d, const float *c, NVNformat f) { (void)d; (void)c; (void)f; return 1; }
NVN(nvnDeviceRegisterFastClearDepth, NVNboolean, NVNdevice *d, float z) { (void)d; (void)z; return 1; }
SETTER(nvnDeviceSetWindowOriginMode, NVNdevice, dev_t_, origin, NVNwindowOriginMode)
NVN(nvnDeviceSetDepthMode, void, NVNdevice *d, NVNdepthMode m) {
    (void)d;
    if ((int)m != dm_game.nvn_depth_mode) LOG("[red] the game sets depth mode %d, its shaders were built for %d (game.json depth_mode)", (int)m, dm_game.nvn_depth_mode);
}
// Handles: the descriptor's index; a sampler's from bit 20 on, where a combined handle has it
NVN(nvnDeviceGetImageHandle, NVNimageHandle, const NVNdevice *d, int id) { (void)d; return (NVNimageHandle)id; }
NVN(nvnDeviceGetTextureHandle, NVNtextureHandle, const NVNdevice *d, int tex, int samp) { (void)d; return (uint64_t)tex | (uint64_t)samp << 20; }
NVN(nvnDeviceGetSeparateTextureHandle, NVNseparateTextureHandle, const NVNdevice *d, int id) { (void)d; return (NVNseparateTextureHandle){(uint64_t)id}; }
NVN(nvnDeviceGetSeparateSamplerHandle, NVNseparateSamplerHandle, const NVNdevice *d, int id) { (void)d; return (NVNseparateSamplerHandle){(uint64_t)id << 20}; }
// Counter timestamps are ticks of the guest's 19.2 MHz clock (the backends write guest_ns x 12 / 625)
NVN(nvnDeviceGetTimestampInNanoseconds, uint64_t, const NVNdevice *d, const NVNcounterData *c) { (void)d; return c->timestamp * 625 / 12; }
NVN(nvnDeviceGetCurrentTimestampInNanoseconds, uint64_t, const NVNdevice *d) { (void)d; return guest_ns(); }

// ---------- Queue: the host needs none of its memory ----------
NVN(nvnQueueBuilderSetDefaults, void, NVNqueueBuilder *b) { (void)b; }
NVN(nvnQueueBuilderSetDevice, void, NVNqueueBuilder *b, NVNdevice *d) { (void)b; (void)d; }
NVN(nvnQueueBuilderSetFlags, void, NVNqueueBuilder *b, int f) { (void)b; (void)f; }
NVN(nvnQueueBuilderSetCommandMemorySize, void, NVNqueueBuilder *b, size_t n) { (void)b; (void)n; }
NVN(nvnQueueBuilderSetComputeMemorySize, void, NVNqueueBuilder *b, size_t n) { (void)b; (void)n; }
NVN(nvnQueueBuilderSetControlMemorySize, void, NVNqueueBuilder *b, size_t n) { (void)b; (void)n; }
NVN(nvnQueueBuilderSetCommandFlushThreshold, void, NVNqueueBuilder *b, size_t n) { (void)b; (void)n; }
NVN(nvnQueueInitialize, NVNboolean, NVNqueue *q, const NVNqueueBuilder *b) { (void)b; *(queue_t *)q = (queue_t){MAGIC('Q', 'U', 'E', 'U')}; return 1; }
NVN(nvnQueueFlush, void, NVNqueue *q) { (void)q; }
// one queue: already ordered
NVN(nvnQueueWaitSync, NVNboolean, NVNqueue *q, const NVNsync *s) { (void)q; uint64_t f; return sync_fence_load((const sync_t *)s, &f); }

// ---------- Syncs: a submission's fence ----------
NVN(nvnSyncInitialize, NVNboolean, NVNsync *s, NVNdevice *d) { (void)d; *(sync_t *)s = (sync_t){.magic = MAGIC('S', 'Y', 'N', 'C')}; return 1; }
FINALIZER(nvnSyncFinalize, NVNsync)
NVN(nvnQueueFenceSync, void, NVNqueue *q, NVNsync *s, NVNsyncCondition c, int f) { (void)q; (void)c; (void)f; sync_fence_store((sync_t *)s, mtl_last_fence()); }
NVN(nvnSyncWait, NVNsyncWaitResult, const NVNsync *s, uint64_t timeout) {
    uint64_t fence; if (!sync_fence_load((const sync_t *)s, &fence)) return NVN_SYNC_WAIT_RESULT_FAILED;   // never fenced: as the SDK
    if (mtl_wait(fence, 0)) return NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED;
    return mtl_wait(fence, timeout) ? NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED : NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
}

// ---------- Memory pools: the game's own memory, at the same address for the CPU and the GPU ----------
NVN(nvnMemoryPoolBuilderSetDefaults, void, NVNmemoryPoolBuilder *b) { *(pool_builder_t *)b = (pool_builder_t){0}; }
SETTER(nvnMemoryPoolBuilderSetDevice, NVNmemoryPoolBuilder, pool_builder_t, dev, NVNdevice *)
NVN(nvnMemoryPoolBuilderSetStorage, void, NVNmemoryPoolBuilder *b, void *m, size_t n) { ((pool_builder_t *)b)->mem = m; ((pool_builder_t *)b)->size = n; }
SETTER(nvnMemoryPoolBuilderSetFlags, NVNmemoryPoolBuilder, pool_builder_t, flags, int)
NVN(nvnMemoryPoolInitialize, NVNboolean, NVNmemoryPool *p, const NVNmemoryPoolBuilder *b) {
    const pool_builder_t *s = (const pool_builder_t *)b;
    if (!s->mem || !s->size) { LOG("[red] MemoryPoolInitialize: no storage (flags %#x)", s->flags); return 0; }
    *(pool_t *)p = (pool_t){.magic = MAGIC('P', 'O', 'O', 'L'), .flags = s->flags, .mem = s->mem, .size = s->size}; mtl_pool_add(s->mem, s->size); return 1;
}
NVN(nvnMemoryPoolFinalize, void, NVNmemoryPool *p) { mtl_pool_del(((pool_t *)p)->mem); ((pool_t *)p)->magic = 0; }
NVN(nvnMemoryPoolFlushMappedRange, void, const NVNmemoryPool *p, ptrdiff_t off, size_t n) { (void)p; (void)off; (void)n; }
GETTER(nvnMemoryPoolGetBufferAddress, NVNbufferAddress, NVNmemoryPool, pool_t, mem)
GETTER(nvnMemoryPoolMap, void *, NVNmemoryPool, pool_t, mem)
GETTER(nvnMemoryPoolGetSize, size_t, NVNmemoryPool, pool_t, size)
GETTER(nvnMemoryPoolGetFlags, NVNmemoryPoolFlags, NVNmemoryPool, pool_t, flags)

// ---------- Buffers: a range of a pool ----------
// (Unity sets the device first)
NVN(nvnBufferBuilderSetDefaults, void, NVNbufferBuilder *b) { *(buf_builder_t *)b = (buf_builder_t){.dev = ((buf_builder_t *)b)->dev}; }
SETTER(nvnBufferBuilderSetDevice, NVNbufferBuilder, buf_builder_t, dev, NVNdevice *)
NVN(nvnBufferBuilderSetStorage, void, NVNbufferBuilder *b, NVNmemoryPool *p, ptrdiff_t off, size_t n) {
    buf_builder_t *o = (buf_builder_t *)b; o->pool = (pool_t *)p; o->off = off; o->size = n;
}
NVN(nvnBufferInitialize, NVNboolean, NVNbuffer *b, const NVNbufferBuilder *bb) {
    const buf_builder_t *s = (const buf_builder_t *)bb;
    if (!s->pool || (uint64_t)s->off + s->size > s->pool->size) { LOG("[red] BufferInitialize: %#llx bytes at %#llx, past the pool's end", s->size, s->off); return 0; }
    *(buf_t *)b = (buf_t){MAGIC('B', 'U', 'F', 0), s->pool, s->off, s->size, s->pool->mem + s->off}; return 1;
}
FINALIZER(nvnBufferFinalize, NVNbuffer)
GETTER(nvnBufferMap, void *, NVNbuffer, buf_t, mem)
GETTER(nvnBufferGetAddress, NVNbufferAddress, NVNbuffer, buf_t, mem)
GETTER(nvnBufferGetMemoryPool, NVNmemoryPool *, NVNbuffer, buf_t, pool)
GETTER(nvnBufferGetMemoryOffset, ptrdiff_t, NVNbuffer, buf_t, off)
GETTER(nvnBufferGetSize, size_t, NVNbuffer, buf_t, size)
NVN(nvnBufferFlushMappedRange, void, const NVNbuffer *b, ptrdiff_t off, size_t n) { (void)b; (void)off; (void)n; }
NVN(nvnBufferInvalidateMappedRange, void, const NVNbuffer *b, ptrdiff_t off, size_t n) { (void)b; (void)off; (void)n; }

// ---------- Descriptor pools: the game has one of textures and one of samplers, so an ID says which ----------
NVN(nvnTexturePoolInitialize, NVNboolean, NVNtexturePool *t, const NVNmemoryPool *p, ptrdiff_t off, int n) { (void)t; (void)p; (void)off; (void)n; return 1; }
NVN(nvnTexturePoolFinalize, void, NVNtexturePool *t) { (void)t; }
NVN(nvnTexturePoolRegisterTexture, void, const NVNtexturePool *p, int id, const NVNtexture *t, const NVNtextureView *v) {
    (void)p; mtl_reg_tex(id, (const tex_t *)t, (const view_t *)v);
}
NVN(nvnTexturePoolRegisterImage, void, const NVNtexturePool *p, int id, const NVNtexture *t, const NVNtextureView *v) {
    (void)p; mtl_reg_tex(id, (const tex_t *)t, (const view_t *)v);
}
NVN(nvnSamplerPoolInitialize, NVNboolean, NVNsamplerPool *s, const NVNmemoryPool *p, ptrdiff_t off, int n) { (void)s; (void)p; (void)off; (void)n; return 1; }
NVN(nvnSamplerPoolFinalize, void, NVNsamplerPool *s) { (void)s; }
NVN(nvnSamplerPoolRegisterSampler, void, const NVNsamplerPool *p, int id, const NVNsampler *s) { (void)p; mtl_reg_samp(id, &((const samp_t *)s)->p); }

// ---------- Samplers ----------
NVN(nvnSamplerBuilderSetDefaults, void, NVNsamplerBuilder *b) {
    ((samp_builder_t *)b)->p = (samp_par){.minf = NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR, .magf = NVN_MAG_FILTER_LINEAR, .ws = NVN_WRAP_MODE_REPEAT, .wt = NVN_WRAP_MODE_REPEAT, .wr = NVN_WRAP_MODE_REPEAT,
                                          .cmp_func = NVN_COMPARE_FUNC_LESS, .aniso = 1};
}
SETTER(nvnSamplerBuilderSetDevice, NVNsamplerBuilder, samp_builder_t, dev, NVNdevice *)
NVN(nvnSamplerBuilderSetMinMagFilter, void, NVNsamplerBuilder *b, NVNminFilter mi, NVNmagFilter ma) {
    samp_par *o = &((samp_builder_t *)b)->p; o->minf = (uint8_t)mi; o->magf = (uint8_t)ma;
}
NVN(nvnSamplerBuilderSetWrapMode, void, NVNsamplerBuilder *b, NVNwrapMode s, NVNwrapMode t, NVNwrapMode r) {
    samp_par *o = &((samp_builder_t *)b)->p; o->ws = (uint8_t)s; o->wt = (uint8_t)t; o->wr = (uint8_t)r;
}
SETTER(nvnSamplerBuilderSetLodBias, NVNsamplerBuilder, samp_builder_t, p.lod_bias, float)
NVN(nvnSamplerBuilderSetCompare, void, NVNsamplerBuilder *b, NVNcompareMode m, NVNcompareFunc f) {
    samp_par *o = &((samp_builder_t *)b)->p; o->cmp_mode = (uint8_t)m; o->cmp_func = (uint8_t)f;
}
SETTER(nvnSamplerBuilderSetMaxAnisotropy, NVNsamplerBuilder, samp_builder_t, p.aniso, float)
NVN(nvnSamplerInitialize, NVNboolean, NVNsampler *s, const NVNsamplerBuilder *b) {
    *(samp_t *)s = (samp_t){MAGIC('S', 'M', 'P', 0), ((const samp_builder_t *)b)->p}; return 1;
}
FINALIZER(nvnSamplerFinalize, NVNsampler)

// ---------- Programs ----------
#include <CommonCrypto/CommonDigest.h>
NVN(nvnProgramInitialize, NVNboolean, NVNprogram *p, NVNdevice *d) { (void)d; *(prog_t *)p = (prog_t){.magic = MAGIC('P', 'R', 'O', 'G')}; return 1; }
FINALIZER(nvnProgramFinalize, NVNprogram)
// A shader's key, the name of its translation: the first 8 bytes of sha256(control section of 0x880 bytes + code), as the offline tools compute it
// (gfx/tools, engines/unity/shader_extract.py). The control section alone is not enough: different code has the same one
static void shader_key(const NVNshaderData *sd, uint8_t key[8]) {
    enum { CONTROL = 0x880 }; const uint8_t *control = sd->control; uint32_t head[9], code; memcpy(head, control, sizeof head);
    memcpy(&code, control + 0x704, sizeof code);
    if (head[0] != 0x98761234 || head[1] != 1 || head[2] != 16 || head[8] != CONTROL) RED_ONCE("a shader's control section is version %u.%u with %#x bytes, not 1.16", head[1], head[2], head[8]);
    uint8_t digest[CC_SHA256_DIGEST_LENGTH]; CC_SHA256_CTX h; CC_SHA256_Init(&h); CC_SHA256_Update(&h, control, CONTROL);
    CC_SHA256_Update(&h, (const void *)(uintptr_t)sd->data, code);
    CC_SHA256_Final(digest, &h); memcpy(key, digest, 8);
}
// Graphics code starts with a marker and 0x30 bytes of header, then the shader header: its type in bits 0-4, the stage in bits 10-13; anything else is compute
static uint8_t shader_stage(const NVNshaderData *sd) {
    const uint32_t *d = (const uint32_t *)(uintptr_t)sd->data; if (d[0] != 0x12345678) return STAGE_COMPUTE;
    switch (d[12] & 0x3c1f) { case 1 | 1 << 10: return STAGE_VERTEX; case 2 | 5 << 10: return STAGE_PIXEL; }
    RED_ONCE("a shader that is neither vertex, pixel nor compute (header %#x)", d[12]); return STAGES;
}
// the console needs the control section during this call only, and Unity reuses its memory
NVN(nvnProgramSetShaders, NVNboolean, NVNprogram *p, int n, const NVNshaderData *sd) {
    prog_t *o = (prog_t *)p; if (n < 0 || n > STAGES) { LOG("[red] ProgramSetShaders: %d stages", n); return 0; }
    o->nstage = (uint32_t)n; for (int i = 0; i < n; i++) { shader_key(&sd[i], o->key[i]); o->kstage[i] = shader_stage(&sd[i]); }
    return 1;
}

// ---------- State objects: small values the game copies ----------
NVN(nvnBlendStateSetDefaults, void, NVNblendState *s) {
    *(blend_st *)s = (blend_st){0, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_EQUATION_ADD, NVN_BLEND_EQUATION_ADD};
}
SETTER(nvnBlendStateSetBlendTarget, NVNblendState, blend_st, target, int)
NVN(nvnBlendStateSetBlendFunc, void, NVNblendState *s, NVNblendFunc sr, NVNblendFunc dr, NVNblendFunc sa, NVNblendFunc da) {
    blend_st *o = (blend_st *)s; o->src_rgb = sr; o->dst_rgb = dr; o->src_a = sa; o->dst_a = da;
}
NVN(nvnBlendStateSetBlendEquation, void, NVNblendState *s, NVNblendEquation rgb, NVNblendEquation a) {
    ((blend_st *)s)->eq_rgb = rgb; ((blend_st *)s)->eq_a = a;
}
NVN(nvnColorStateSetDefaults, void, NVNcolorState *s) { *(color_st *)s = (color_st){0}; }
NVN(nvnColorStateSetLogicOp, void, NVNcolorState *s, NVNlogicOp op) {
    (void)s; if (op != NVN_LOGIC_OP_COPY) RED_ONCE("logic operation %d: Metal has none", (int)op);
}
NVN(nvnColorStateSetAlphaTest, void, NVNcolorState *s, NVNalphaFunc f) {
    (void)s; if (f != NVN_ALPHA_FUNC_ALWAYS) RED_ONCE("alpha test %d: no shader of the game was built with one", (int)f);
}
NVN(nvnColorStateSetBlendEnable, void, NVNcolorState *s, int i, uint32_t on) {
    color_st *o = (color_st *)s; o->blend_en = ON(on) ? o->blend_en | 1u << i : o->blend_en & ~(1u << i);
}
NVN(nvnChannelMaskStateSetDefaults, void, NVNchannelMaskState *s) { ((chmask_st *)s)->mask = ~0u; }
NVN(nvnChannelMaskStateSetChannelMask, void, NVNchannelMaskState *s, int i, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    uint32_t m = (uint32_t)(ON(r) | ON(g) << 1 | ON(b) << 2 | ON(a) << 3); chmask_st *o = (chmask_st *)s; o->mask = (o->mask & ~(0xfu << 4 * i)) | m << 4 * i;
}
NVN(nvnMultisampleStateSetDefaults, void, NVNmultisampleState *s) { *(ms_st *)s = (ms_st){0}; }
NVN(nvnMultisampleStateSetMultisampleEnable, void, NVNmultisampleState *s, uint32_t on) { (void)s; (void)on; }   // (the targets' samples say it)
NVN(nvnMultisampleStateSetSamples, void, NVNmultisampleState *s, int n) { (void)s; (void)n; }
NVN(nvnMultisampleStateSetAlphaToCoverageEnable, void, NVNmultisampleState *s, uint32_t on) { ((ms_st *)s)->a2c = ON(on); }
NVN(nvnPolygonStateSetDefaults, void, NVNpolygonState *s) { *(poly_st *)s = (poly_st){NVN_FACE_NONE, NVN_FRONT_FACE_CCW, NVN_POLYGON_MODE_FILL, 0}; }
SETTER(nvnPolygonStateSetCullFace, NVNpolygonState, poly_st, cull, NVNface)
SETTER(nvnPolygonStateSetFrontFace, NVNpolygonState, poly_st, front, NVNfrontFace)
SETTER(nvnPolygonStateSetPolygonMode, NVNpolygonState, poly_st, mode, NVNpolygonMode)
SETTER(nvnPolygonStateSetPolygonOffsetEnables, NVNpolygonState, poly_st, offset_en, int)
NVN(nvnDepthStencilStateSetDefaults, void, NVNdepthStencilState *s) {
    *(ds_st *)s = (ds_st){0, 1, NVN_DEPTH_FUNC_LESS, 0, NVN_STENCIL_FUNC_ALWAYS, NVN_STENCIL_FUNC_ALWAYS, NVN_STENCIL_OP_KEEP, NVN_STENCIL_OP_KEEP, NVN_STENCIL_OP_KEEP, NVN_STENCIL_OP_KEEP, NVN_STENCIL_OP_KEEP, NVN_STENCIL_OP_KEEP};
}
NVN(nvnDepthStencilStateSetDepthTestEnable, void, NVNdepthStencilState *s, uint32_t on) { ((ds_st *)s)->dt = ON(on); }
NVN(nvnDepthStencilStateSetDepthWriteEnable, void, NVNdepthStencilState *s, uint32_t on) { ((ds_st *)s)->dw = ON(on); }
SETTER(nvnDepthStencilStateSetDepthFunc, NVNdepthStencilState, ds_st, df, NVNdepthFunc)
NVN(nvnDepthStencilStateSetStencilTestEnable, void, NVNdepthStencilState *s, uint32_t on) { ((ds_st *)s)->st = ON(on); }
NVN(nvnDepthStencilStateSetStencilFunc, void, NVNdepthStencilState *s, NVNface f, NVNstencilFunc fn) {
    ds_st *o = (ds_st *)s; if (f & NVN_FACE_FRONT) o->sf_f = fn; if (f & NVN_FACE_BACK) o->sf_b = fn;
}
NVN(nvnDepthStencilStateSetStencilOp, void, NVNdepthStencilState *s, NVNface f, NVNstencilOp fail, NVNstencilOp zfail, NVNstencilOp zpass) {
    ds_st *o = (ds_st *)s;
    if (f & NVN_FACE_FRONT) { o->fail_f = fail; o->zfail_f = zfail; o->zpass_f = zpass; }
    if (f & NVN_FACE_BACK) { o->fail_b = fail; o->zfail_b = zfail; o->zpass_b = zpass; }
}
NVN(nvnVertexAttribStateSetDefaults, void, NVNvertexAttribState *s) { *(va_st *)s = (va_st){0}; }
NVN(nvnVertexAttribStateSetFormat, void, NVNvertexAttribState *s, NVNformat f, ptrdiff_t off) { ((va_st *)s)->fmt = f; ((va_st *)s)->offset = (uint32_t)off; }
SETTER(nvnVertexAttribStateSetStreamIndex, NVNvertexAttribState, va_st, stream, int)
NVN(nvnVertexStreamStateSetDefaults, void, NVNvertexStreamState *s) { *(vs_st *)s = (vs_st){0}; }
SETTER(nvnVertexStreamStateSetStride, NVNvertexStreamState, vs_st, stride, ptrdiff_t)
SETTER(nvnVertexStreamStateSetDivisor, NVNvertexStreamState, vs_st, divisor, int)
