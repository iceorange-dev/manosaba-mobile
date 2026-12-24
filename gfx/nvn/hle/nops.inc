// gfx/nvn/hle/nops.inc, part of hle_nvn.c (included there in order, one translation unit): Commands with nothing to do here (counted), depth bounds, the no-op list
// Commands that only affect GPU state / only execute on the GPU: the null device only counts them (the thunk has already counted)
static void nvn_nop(void) {}
// Depth bounds (plan item 64c): fragments whose stored depth lies outside [near, far] are discarded, as Metal's setDepthTestMinBound:maxBound:
// does on macOS / iOS 26 (nvn_mtl.m enc_r_depth_bounds); before, they were ignored with a red line
NVN(nvnCommandBufferSetDepthBounds, void, NVNcommandBuffer *cb, uint32_t enable, float n, float f) { *REC(cb, OP_DEPTH_BOUNDS, p_depth_bounds) = (p_depth_bounds){B(enable) != 0, n, f}; }
// Maxwell hardware settings with nothing in Metal to set (plan item 64a): lossy colour reduction (enabling it is reported: Metal stores exactly, which
// is never worse), its thresholds, and 32-bit float depth compression in ZCull (Metal's hidden surface removal is its own)
NVN(nvnCommandBufferSetColorReductionEnable, void, NVNcommandBuffer *c, uint32_t on) { (void)c; if (B(on)) { static int once; if (!once++) LOG("[nvn] CommandBufferSetColorReductionEnable(1): Metal has no lossy colour reduction, colours stored exactly"); } }
NVN(nvnCommandBufferSetColorReductionThresholds, void, NVNcommandBuffer *c, int format_class, int a, int b) { (void)c; (void)format_class; (void)a; (void)b; }
NVN(nvnCommandBufferSetZCullZF32CompressionEnable, void, NVNcommandBuffer *c, uint32_t on) { (void)c; (void)on; }
// Automatic GPU checkpoints are a debugging aid of the console; accepted (bayonetta3-mobile read the shipped SDK's version: it returns 1)
NVN(nvnDeviceSetAutomaticCheckpointsMask, NVNboolean, NVNdevice *d, int mask) { (void)d; (void)mask; return 1; }
// SetPatchSize, MultiDrawArrays / ElementsIndirectCount, DispatchComputeIndirect and DownsampleTextureView used to be listed here, so a game calling
// them lost draws, dispatches or a downsample without a line: they go to the red-reporting stub now (upstream d2r-mobile 44a6770; nxnative has
// DispatchComputeIndirect / DrawElementsIndirect and Downsample as a resolve, for when a game calls them). SetDepthBounds is above (plan item 64c)
#define NOP(name) DM_TABLE(swhle) static const hle_ent hle_nop_##name = {#name, (void *)nvn_nop, 0};
// WaitSync / WaitEvent: one Metal / Vulkan queue runs everything in submission order (stream_queue_once), so what they wait for is already done
NOP(nvnCommandBufferWaitSync)
NOP(nvnCommandBufferSetShaderScratchMemory)
NOP(nvnCommandBufferPushDebugGroupDynamic)
NOP(nvnCommandBufferPopDebugGroup)
NOP(nvnCommandBufferInsertDebugMarkerDynamic)
NOP(nvnCommandBufferWaitEvent)
NOP(nvnWindowFinalize)
NOP(nvnCommandBufferSaveZCullData)
NOP(nvnCommandBufferRestoreZCullData)
NOP(nvnCommandBufferSetPointSize)
NOP(nvnDeviceSetDebugLabel)
NOP(nvnQueueSetDebugLabel)
NOP(nvnWindowSetDebugLabel)
NOP(nvnProgramSetDebugLabel)
NOP(nvnMemoryPoolSetDebugLabel)
NOP(nvnTexturePoolSetDebugLabel)
NOP(nvnSamplerPoolSetDebugLabel)
NOP(nvnBufferSetDebugLabel)
NOP(nvnTextureSetDebugLabel)
NOP(nvnSamplerSetDebugLabel)
NOP(nvnCommandBufferSetDebugLabel)
NOP(nvnSyncSetDebugLabel)
