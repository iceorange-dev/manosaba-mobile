// Part of hle_nvn.c: command buffers. Each call records one command (nvn_obj.h) into the command memory the game gave; core/exec.c replays the list at
// submit, where it lies: the game records over it only once the list is dead
#define CB(c) ((cmd_t *)(c))
enum { JUMP_SIZE = offsetof(command, list) + sizeof(void *), HOST_SEGMENT = 256 << 10 };

NVN(nvnCommandBufferInitialize, NVNboolean, NVNcommandBuffer *c, NVNdevice *d) { *CB(c) = (cmd_t){.magic = MAGIC('C', 'M', 'D', 'B'), .dev = d}; return 1; }
NVN(nvnCommandBufferFinalize, void, NVNcommandBuffer *c) { CB(c)->magic = 0; }
NVN(nvnCommandBufferSetMemoryCallback, void, NVNcommandBuffer *c, PFNNVNCOMMANDBUFFERMEMORYCALLBACKPROC cb) { CB(c)->cb = cb; }
NVN(nvnCommandBufferSetMemoryCallbackData, void, NVNcommandBuffer *c, void *d) { CB(c)->cb_data = d; }
NVN(nvnCommandBufferAddControlMemory, void, NVNcommandBuffer *c, void *m, size_t n) { (void)c; (void)m; (void)n; }

static void add_segment(cmd_t *o, uint8_t *mem, size_t n) {   // the list goes on there, linked by a JUMP in the room every segment keeps at its end
    uint8_t *start = (uint8_t *)(((uintptr_t)mem + 7) & ~(uintptr_t)7);
    if (o->begin) { command *j = (command *)o->cur; j->op = OP_JUMP; j->size = JUMP_SIZE; j->list = start; }
    else if (o->recording) o->begin = start;
    o->cur = start; o->end = mem + n;
}
NVN(nvnCommandBufferAddCommandMemory, void, NVNcommandBuffer *c, const NVNmemoryPool *p, ptrdiff_t off, size_t n) {
    // (anything else: the game has none left)
    const pool_t *pool = (const pool_t *)p; if (pool && pool->mem && n >= 64) add_segment(CB(c), pool->mem + off, n);
}
static command *put(cmd_t *o, op_kind op, size_t size) {
    size = (size + 7) & ~(size_t)7;
    for (int tries = 0; !o->cur || o->cur + size + JUMP_SIZE > o->end; tries++) {
        if (tries < 2 && o->cb) { o->cb((NVNcommandBuffer *)o, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY, size + JUMP_SIZE, o->cb_data); continue; }
        LOG("[red] [nvn] the game has no command memory left: %d KB of the host's, never freed", HOST_SEGMENT >> 10);   // (when its list is dead is not known)
        size_t n = MAX(size + JUMP_SIZE, (size_t)HOST_SEGMENT); uint8_t *mem = malloc(n); if (!mem) die("no command memory"); add_segment(o, mem, n);
    }
    command *r = (command *)o->cur; memset(r, 0, size); r->op = op; r->size = (uint32_t)size; o->cur += size; return r;
}
NVN(nvnCommandBufferBeginRecording, void, NVNcommandBuffer *c) {
    cmd_t *o = CB(c); if (o->recording) LOG("[red] BeginRecording twice"); o->recording = 1; o->begin = o->cur;
}
NVN(nvnCommandBufferEndRecording, NVNcommandHandle, NVNcommandBuffer *c) {
    cmd_t *o = CB(c); put(o, OP_END, offsetof(command, list)); NVNcommandHandle h = (NVNcommandHandle)o->begin; o->recording = 0; o->begin = NULL; return h;
}
NVN(nvnCommandBufferIsRecording, NVNboolean, const NVNcommandBuffer *c) { return ((const cmd_t *)c)->recording != 0; }

// RECORD(buffer, op, member) = its value; RECORD_N: a member ending in an array of which n elements are used
#define RECORD_SIZE(member) (offsetof(command, member) + sizeof(((command *)0)->member))
#define RECORD(c, op, member) put(CB(c), op, RECORD_SIZE(member))->member
#define RECORD_N(c, op, member, array, n) (&put(CB(c), op, offsetof(command, member.array) + sizeof(((command *)0)->member.array[0]) * (size_t)(n))->member)

NVN(nvnCommandBufferCallCommands, void, NVNcommandBuffer *c, int n, const NVNcommandHandle *h) {
    for (int i = 0; i < n; i++) RECORD(c, OP_CALL, list) = (const void *)(uintptr_t)h[i];
}

// ---------- Targets, clears, draws ----------
static void copy_view(view_t *dst, uint8_t *has, const NVNtextureView *v) { *has = v != NULL; if (v) *dst = *(const view_t *)v; }
NVN(nvnCommandBufferSetRenderTargets, void, NVNcommandBuffer *c, int n, const NVNtexture *const *ct, const NVNtextureView *const *cv, const NVNtexture *dt, const NVNtextureView *dv) {
    if (n < 0 || n > 8) die("SetRenderTargets: %d targets", n);
    p_set_rt *r = &RECORD(c, OP_SET_RT, set_rt); r->n = n;
    for (int i = 0; i < n; i++) { r->color[i] = ct ? tex_snap(ct[i]) : NULL; copy_view(&r->cview[i], &r->has_cview[i], cv ? cv[i] : NULL); }
    r->depth = tex_snap(dt); copy_view(&r->dview, &r->has_dview, dv);
}
NVN(nvnCommandBufferClearColor, void, NVNcommandBuffer *c, int index, const float *v, int mask) {
    RECORD(c, OP_CLEAR_COLOR, clear_color) = (p_clear_color){index, mask, {v[0], v[1], v[2], v[3]}};
}
NVN(nvnCommandBufferClearDepthStencil, void, NVNcommandBuffer *c, float depth, uint32_t dmask, int stencil, int smask) {
    RECORD(c, OP_CLEAR_DS, clear_ds) = (p_clear_ds){depth, ON(dmask), stencil, smask};
}
NVN(nvnCommandBufferDrawArraysInstanced, void, NVNcommandBuffer *c, NVNdrawPrimitive pr, int first, int n, int base, int instances) {
    RECORD(c, OP_DRAW, draw) = (p_draw){pr, first, n, instances, base};
}
NVN(nvnCommandBufferDrawArrays, void, NVNcommandBuffer *c, NVNdrawPrimitive pr, int first, int n) {
    h_nvnCommandBufferDrawArraysInstanced(c, pr, first, n, 0, 1);
}
NVN(nvnCommandBufferDrawElementsInstanced, void, NVNcommandBuffer *c, NVNdrawPrimitive pr, NVNindexType it, int n, NVNbufferAddress ib, int bv, int base, int instances) {
    RECORD(c, OP_DRAW_IDX, draw_idx) = (p_draw_idx){pr, it, n, bv, base, instances, ib};
}
NVN(nvnCommandBufferDrawElementsBaseVertex, void, NVNcommandBuffer *c, NVNdrawPrimitive pr, NVNindexType it, int n, NVNbufferAddress ib, int bv) {
    h_nvnCommandBufferDrawElementsInstanced(c, pr, it, n, ib, bv, 0, 1);
}
NVN(nvnCommandBufferDispatchCompute, void, NVNcommandBuffer *c, int x, int y, int z) { RECORD(c, OP_DISPATCH, dispatch) = (p_dispatch){x, y, z}; }

// ---------- State ----------
NVN(nvnCommandBufferSetViewport, void, NVNcommandBuffer *c, int x, int y, int w, int h) { RECORD(c, OP_VIEWPORT, viewport) = (p_scissor){x, y, w, h}; }
NVN(nvnCommandBufferSetScissor, void, NVNcommandBuffer *c, int x, int y, int w, int h) { RECORD(c, OP_SCISSOR, scissor) = (p_scissor){x, y, w, h}; }
NVN(nvnCommandBufferSetDepthRange, void, NVNcommandBuffer *c, float n, float f) {
    const float v[2] = {n, f}; memcpy(RECORD(c, OP_DEPTH_RANGE, depth_range), v, sizeof v);
}
NVN(nvnCommandBufferSetDepthClamp, void, NVNcommandBuffer *c, uint32_t on) { RECORD(c, OP_DEPTH_CLAMP, on) = ON(on); }
NVN(nvnCommandBufferSetRasterizerDiscard, void, NVNcommandBuffer *c, uint32_t on) { RECORD(c, OP_RASTER_DISCARD, on) = ON(on); }
NVN(nvnCommandBufferSetPolygonOffsetClamp, void, NVNcommandBuffer *c, float factor, float units, float clamp) {
    RECORD(c, OP_POLY_OFFSET, poly_offset) = (p_poly_offset){factor, units, clamp};
}
NVN(nvnCommandBufferSetStencilValueMask, void, NVNcommandBuffer *c, NVNface f, int m) {
    RECORD(c, OP_STENCIL, stencil) = (p_stencil){STENCIL_VALUE_MASK, f, (uint32_t)m};
}
NVN(nvnCommandBufferSetStencilMask, void, NVNcommandBuffer *c, NVNface f, int m) {
    RECORD(c, OP_STENCIL, stencil) = (p_stencil){STENCIL_WRITE_MASK, f, (uint32_t)m};
}
NVN(nvnCommandBufferSetStencilRef, void, NVNcommandBuffer *c, NVNface f, int v) { RECORD(c, OP_STENCIL, stencil) = (p_stencil){STENCIL_REF, f, (uint32_t)v}; }
// the shaders' keys: a game may give the same program others later
NVN(nvnCommandBufferBindProgram, void, NVNcommandBuffer *c, const NVNprogram *p, int stages) {
    const prog_t *prog = (const prog_t *)p; p_bind_program *r = &RECORD(c, OP_BIND_PROGRAM, program); r->stages = stages;
    for (unsigned i = 0; prog && i < prog->nstage; i++) if (prog->kstage[i] < 6) memcpy(&r->shader[prog->kstage[i]], prog->key[i], 8);
}
NVN(nvnCommandBufferBindBlendState, void, NVNcommandBuffer *c, const NVNblendState *s) { RECORD(c, OP_BIND_BLEND, blend) = *(const blend_st *)s; }
NVN(nvnCommandBufferBindColorState, void, NVNcommandBuffer *c, const NVNcolorState *s) { RECORD(c, OP_BIND_COLOR, color) = *(const color_st *)s; }
NVN(nvnCommandBufferBindChannelMaskState, void, NVNcommandBuffer *c, const NVNchannelMaskState *s) {
    RECORD(c, OP_BIND_CHANNEL_MASK, channel_mask) = *(const chmask_st *)s;
}
NVN(nvnCommandBufferBindMultisampleState, void, NVNcommandBuffer *c, const NVNmultisampleState *s) {
    RECORD(c, OP_BIND_MULTISAMPLE, multisample) = *(const ms_st *)s;
}
NVN(nvnCommandBufferBindPolygonState, void, NVNcommandBuffer *c, const NVNpolygonState *s) { RECORD(c, OP_BIND_POLYGON, polygon) = *(const poly_st *)s; }
NVN(nvnCommandBufferBindDepthStencilState, void, NVNcommandBuffer *c, const NVNdepthStencilState *s) {
    RECORD(c, OP_BIND_DEPTH_STENCIL, depth_stencil) = *(const ds_st *)s;
}

// ---------- Bindings ----------
static void check_slots(const char *what, int first, int n, int room) {
    if (first < 0 || n < 0 || first + n > room) die("%s: slots %d + %d of %d", what, first, n, room);
}
NVN(nvnCommandBufferBindVertexAttribState, void, NVNcommandBuffer *c, int n, const NVNvertexAttribState *s) {
    check_slots("vertex attributes", 0, n, 16); p_bind_vattr *r = RECORD_N(c, OP_BIND_VATTR, vattr, st, n); r->n = n;
    memcpy(r->st, s, sizeof *r->st * (size_t)n);
}
NVN(nvnCommandBufferBindVertexStreamState, void, NVNcommandBuffer *c, int n, const NVNvertexStreamState *s) {
    check_slots("vertex streams", 0, n, 16); p_bind_vstream *r = RECORD_N(c, OP_BIND_VSTREAM, vstream, st, n); r->n = n;
    memcpy(r->st, s, sizeof *r->st * (size_t)n);
}
NVN(nvnCommandBufferBindVertexBuffers, void, NVNcommandBuffer *c, int first, int n, const NVNbufferRange *rg) {
    check_slots("vertex buffers", first, n, 16); p_bind_vbuf *r = RECORD_N(c, OP_BIND_VBUF, vbuf, r, n); r->first = first; r->n = n;
    memcpy(r->r, rg, sizeof *rg * (size_t)n);
}
NVN(nvnCommandBufferBindVertexBuffer, void, NVNcommandBuffer *c, int i, NVNbufferAddress a, size_t n) {
    const NVNbufferRange r = {a, n}; h_nvnCommandBufferBindVertexBuffers(c, i, 1, &r);
}
NVN(nvnCommandBufferBindUniformBuffer, void, NVNcommandBuffer *c, NVNshaderStage st, int i, NVNbufferAddress a, size_t n) {
    RECORD(c, OP_BIND_UBO, buffer) = (p_bind_buf){st, i, a, n};
}
NVN(nvnCommandBufferBindUniformBuffers, void, NVNcommandBuffer *c, NVNshaderStage st, int first, int n, const NVNbufferRange *r) {
    for (int i = 0; i < n; i++) h_nvnCommandBufferBindUniformBuffer(c, st, first + i, r[i].address, r[i].size);
}
NVN(nvnCommandBufferBindStorageBuffer, void, NVNcommandBuffer *c, NVNshaderStage st, int i, NVNbufferAddress a, size_t n) {
    RECORD(c, OP_BIND_SSBO, buffer) = (p_bind_buf){st, i, a, n};
}
static void bind_handle(NVNcommandBuffer *c, op_kind op, int stage, int i, uint64_t h) { RECORD(c, op, handle) = (p_bind_handle){stage, i, h}; }
NVN(nvnCommandBufferBindSeparateTexture, void, NVNcommandBuffer *c, NVNshaderStage st, int i, NVNseparateTextureHandle h) {
    bind_handle(c, OP_BIND_TEX, st, i, h.value);
}
NVN(nvnCommandBufferBindSeparateSampler, void, NVNcommandBuffer *c, NVNshaderStage st, int i, NVNseparateSamplerHandle h) {
    bind_handle(c, OP_BIND_SAMP, st, i, h.value);
}
NVN(nvnCommandBufferBindImage, void, NVNcommandBuffer *c, NVNshaderStage st, int i, NVNimageHandle h) { bind_handle(c, OP_BIND_IMG, st, i, h); }

// ---------- Copies, syncs, counters ----------
NVN(nvnCommandBufferCopyBufferToBuffer, void, NVNcommandBuffer *c, NVNbufferAddress src, NVNbufferAddress dst, size_t n, int flags) {
    (void)flags; RECORD(c, OP_COPY_B2B, copy_b2b) = (p_copy_b2b){src, dst, n};
}
// the data as it is now
NVN(nvnCommandBufferUpdateUniformBuffer, void, NVNcommandBuffer *c, NVNbufferAddress buf, size_t room, ptrdiff_t off, size_t n, const void *data) {
    (void)room; p_update_ub *r = RECORD_N(c, OP_UPDATE_UB, update_ub, data, n); r->dst = buf + (uint64_t)off; r->size = n; memcpy(r->data, data, n);
}
static void copy_buffer_texture(NVNcommandBuffer *c, op_kind op, NVNbufferAddress a, const NVNtexture *t, const NVNtextureView *v, const NVNcopyRegion *r) {
    p_copy_b2t *o = &RECORD(c, op, copy_b2t); o->src = a; o->tex = tex_snap(t); copy_view(&o->view, &o->has_view, v); o->r = *r;
}
NVN(nvnCommandBufferCopyBufferToTexture, void, NVNcommandBuffer *c, NVNbufferAddress src, const NVNtexture *t, const NVNtextureView *v, const NVNcopyRegion *r, int flags) {
    (void)flags; copy_buffer_texture(c, OP_COPY_B2T, src, t, v, r);
}
NVN(nvnCommandBufferCopyTextureToBuffer, void, NVNcommandBuffer *c, const NVNtexture *t, const NVNtextureView *v, const NVNcopyRegion *r, NVNbufferAddress dst, int flags) {
    (void)flags; copy_buffer_texture(c, OP_COPY_T2B, dst, t, v, r);
}
NVN(nvnCommandBufferCopyTextureToTexture, void, NVNcommandBuffer *c, const NVNtexture *s, const NVNtextureView *sv, const NVNcopyRegion *sr, const NVNtexture *d, const NVNtextureView *dv, const NVNcopyRegion *dr, int flags) {
    (void)flags; p_copy_t2t *o = &RECORD(c, OP_COPY_T2T, copy_t2t); o->src = tex_snap(s); o->dst = tex_snap(d); o->sr = *sr; o->dr = *dr;
    copy_view(&o->sv, &o->has_sv, sv); copy_view(&o->dv, &o->has_dv, dv);
}
// timestamps; other counters read 0
NVN(nvnCommandBufferReportCounter, void, NVNcommandBuffer *c, NVNcounterType t, NVNbufferAddress a) { (void)t; RECORD(c, OP_REPORT_COUNTER, counter) = a; }

// ---------- Accepted, with nothing to do ----------
static void nothing(void) {}
#define NOTHING(name) DM_TABLE(swhle) static const hle_ent hle_nothing_##name = {#name, (void *)nothing};
NOTHING(nvnCommandBufferBarrier)               // one queue runs everything in submission order, and Metal and Vulkan order what a pass reads
NOTHING(nvnCommandBufferSetTexturePool) NOTHING(nvnCommandBufferSetSamplerPool)   // the game has one of each
NOTHING(nvnCommandBufferSetPrimitiveRestart)   // strips restart at the all-ones index, the only one the game sets
NOTHING(nvnCommandBufferSetConservativeRasterEnable) NOTHING(nvnCommandBufferSetDepthBounds)   // the game turns them off
NOTHING(nvnCommandBufferSetTiledCacheAction) NOTHING(nvnCommandBufferSaveZCullData) NOTHING(nvnCommandBufferRestoreZCullData) NOTHING(nvnCommandBufferSetColorReductionEnable)
NOTHING(nvnCommandBufferSetShaderScratchMemory) NOTHING(nvnCommandBufferSetPointSize) NOTHING(nvnCommandBufferSetLineWidth) NOTHING(nvnWindowFinalize)
NOTHING(nvnQueueSetDebugLabel) NOTHING(nvnWindowSetDebugLabel) NOTHING(nvnProgramSetDebugLabel) NOTHING(nvnMemoryPoolSetDebugLabel) NOTHING(nvnTexturePoolSetDebugLabel)
NOTHING(nvnSamplerPoolSetDebugLabel) NOTHING(nvnBufferSetDebugLabel) NOTHING(nvnTextureSetDebugLabel) NOTHING(nvnSyncSetDebugLabel)
