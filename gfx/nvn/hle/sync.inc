// gfx/nvn/hle/sync.inc, part of hle_nvn.c (included there in order, one translation unit): Sync objects and events
// ---------- Sync / events ----------
// nvnProgramSetShadersExt (NVN 55; TotK main 0x72ff70): each stage is 0x18 bytes = NVNshaderData {data, control} + one 8-byte extension field. The host
// identifies stages by the control section and does not use the extension: converted to plain NVNshaderData for SetShaders. From nxnative (seedds, MIT)
typedef struct { NVNbufferAddress data; const void *control; uint64_t ext; } shader_data_ext;
NVN(nvnProgramSetShadersExt, NVNboolean, NVNprogram *p, int n, const shader_data_ext *sd) {
    if (n < 0 || n > 6) { LOG("[red] ProgramSetShadersExt: %d stages", n); return 0; }
    NVNshaderData plain[6];
    for (int i = 0; i < n; i++) {
        plain[i].data = sd[i].data; plain[i].control = sd[i].control;
        if (sd[i].ext) { static int once; if (!once++) LOG("[nvn] ProgramSetShadersExt: extension field %#llx not used by the host", (unsigned long long)sd[i].ext); }
    }
    return h_nvnProgramSetShaders(p, n, plain);
}
NVN(nvnSyncInitialize, NVNboolean, NVNsync *s, NVNdevice *d) { (void)d; *(sync_t *)s = (sync_t){MAGIC('S', 'Y', 'N', 'C'), 0, 0}; return 1; }
NVN(nvnSyncFinalize, void, NVNsync *s) { ((sync_t *)s)->magic = 0; }
// Fence = "all commands previously submitted to the queue have completed": record the fence value of the most recent submit
NVN(nvnQueueFenceSync, void, NVNqueue *q, NVNsync *s, NVNsyncCondition c, int f) {
    (void)q; (void)c; (void)f;
    uint64_t fe = mtl_last_fence(); sync_fence_store((sync_t *)s, fe);
}
// A sync object that was never fenced: FAILED, as the SDK's NVNsyncWaitResult says (plan item 116; it was TIMEOUT_EXPIRED; dr3-mobile follows the
// SDK too). Counted and logged: neither game does it (the prologue, the cliff save, manosaba: 0). A fenced one is released only after the GPU has
// actually completed up to that fence value
static NVNsyncWaitResult sync_wait(const NVNsync *s, uint64_t timeout);
NVN(nvnSyncWait, NVNsyncWaitResult, const NVNsync *s, uint64_t timeout) {
    NVNsyncWaitResult r = sync_wait(s, timeout);
    if (r == NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED || r == NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED) mtl_wb_fence_done();   // what the GPU wrote is in memory now
    return r;
}
static NVNsyncWaitResult sync_wait(const NVNsync *s, uint64_t timeout) {
    uint64_t fence;
    if (!sync_fence_load((const sync_t *)s, &fence)) {
        static _Atomic uint64_t n; uint64_t k = atomic_fetch_add(&n, 1) + 1;
        if (k <= 3 || !(k & (k - 1))) LOG("[nvn] SyncWait on a sync never fenced (#%llu, timeout %llu ns, sync %p): FAILED", (unsigned long long)k, (unsigned long long)timeout, (const void *)s);
        return NVN_SYNC_WAIT_RESULT_FAILED;
    }
    if (mtl_wait(fence, 0)) return NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED;
    return mtl_wait(fence, timeout) ? NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED : NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
}
NVN(nvnEventBuilderSetDefaults, void, NVNeventBuilder *b) { memset(b, 0, sizeof(ev_builder_t)); }
NVN(nvnEventBuilderSetStorage, void, NVNeventBuilder *b, const NVNmemoryPool *p, int64_t off) { *(ev_builder_t *)b = (ev_builder_t){(const pool_t *)p, off}; }
NVN(nvnEventInitialize, NVNboolean, NVNevent *e, const NVNeventBuilder *b) {
    const ev_builder_t *s = (const ev_builder_t *)b;
    if (!s->pool || !s->pool->mem) { LOG("[red] EventInitialize: no storage"); return 0; }
    *(ev_t *)e = (ev_t){MAGIC('E', 'V', 'N', 'T'), (volatile uint32_t *)(s->pool->mem + s->off)}; return 1;
}
NVN(nvnEventFinalize, void, NVNevent *e) { ((ev_t *)e)->magic = 0; }
NVN(nvnEventGetValue, uint32_t, const NVNevent *e) { return *((const ev_t *)e)->val; }
static void ev_signal(const ev_t *e, int mode, uint32_t v) { if (mode == NVN_EVENT_SIGNAL_MODE_ADD) *e->val += v; else *e->val = v; }
NVN(nvnEventSignal, void, NVNevent *e, NVNeventSignalMode m, uint32_t v) { ev_signal((const ev_t *)e, m, v); }

