// NVN host-side object layout and command record format: shared by hle_nvn.c (interface layer, writes) and nvn_mtl.m (Metal replay layer, reads).
// Objects are stored in place in the NVN object memory allocated by the game, with size not exceeding the reserved size in nvn.h (FITS static assertion).
// State objects (Blend / Color / ... 4–0x18 bytes) are small structs the game copies by value; their layout is packed in place with bit-fields.
#pragma once
#include <stdint.h>
#include <string.h>
#include "nvn.h"
#include "nvn_tex.h"

#define MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define FITS(T, H) _Static_assert(sizeof(T) <= sizeof(H), #T " exceeds the reserved size of " #H)
// nvn.h's sizes come from an older NVN and are not upper bounds for this SDK (NVNtexture is 0x80, NVNtextureView at most 0x10, both smaller than
// nvn.h). Upper bounds read from manosaba 2.0.4b's Unity code — the room it leaves for each object: the next stack local or struct field after it,
// or its allocation size — which every host struct here stays within:
//   TextureView 0x10, Texture 0x80, TextureBuilder 0x80, Buffer 0x30, BufferBuilder 0x40, MemoryPool 0x100, MemoryPoolBuilder 0x40,
//   TexturePool / SamplerPool 0x20, Sampler 0x40, SamplerBuilder 0x40, Program 0x1a0, CommandBuffer 0xa0, Sync 0x48, Queue 0x2000,
//   QueueBuilder 0x80, Window 0x180, WindowBuilder 0x40, DeviceBuilder 0x40, BlendState 8, ColorState 4, ChannelMaskState 4,
//   MultisampleState 0x1c, PolygonState 4, VertexAttribState 4, VertexStreamState 0x10.
// A host struct must not grow past these: the game keeps other data right after the object.

typedef struct { uint32_t flags; } dev_builder_t;                       FITS(dev_builder_t, NVNdeviceBuilder);
typedef struct { uint32_t magic, flags, origin, depth_mode; void *dbg_cb, *dbg_data; } dev_t_;  FITS(dev_t_, NVNdevice);

typedef struct { NVNdevice *dev; uint32_t flags; uint64_t cmd_sz, comp_sz, ctl_sz, flush; void *mem; uint64_t mem_sz; } queue_builder_t;
FITS(queue_builder_t, NVNqueueBuilder);
typedef struct { uint32_t magic; NVNdevice *dev; uint64_t submits; } queue_t;                 FITS(queue_t, NVNqueue);

typedef struct { NVNdevice *dev; void *mem; uint64_t size; uint32_t flags; } pool_builder_t;  FITS(pool_builder_t, NVNmemoryPoolBuilder);
typedef struct { uint32_t magic, flags; uint8_t *mem; uint64_t size; } pool_t;                FITS(pool_t, NVNmemoryPool);

// Buffer: GPU address = memory of its pool + offset (pool memory is the CPU address); serial serves as the debug ID
typedef struct { NVNdevice *dev; pool_t *pool; int64_t off; uint64_t size; } buf_builder_t;  FITS(buf_builder_t, NVNbufferBuilder);
typedef struct { uint32_t magic; pool_t *pool; int64_t off; uint64_t size; uint8_t *mem; uint64_t serial; } buf_t;  FITS(buf_t, NVNbuffer);

typedef struct { const pool_t *pool; int64_t off; int32_t n, base; } dpool_t;                 // Texture / sampler descriptor pool; base: its IDs' start in the replay's tables (plan item 64e)
FITS(dpool_t, NVNtexturePool); FITS(dpool_t, NVNsamplerPool);

typedef struct {
    NVNdevice *dev; nvn_texdesc d; pool_t *pool; int64_t off;
    uint8_t has_layout, layout[8];
} tex_builder_t;                                                                             FITS(tex_builder_t, NVNtextureBuilder);
// The texture object must fit in 0x80 bytes: this SDK's NVNtexture is really 0x80 (Unity's swapchain texture array has a 0x80 stride; Unity copies texture objects by value, only 0x80 bytes,
// followed directly by its own fields); the 0xC0 in nvn.h (DWARF reconstruction, NVN 53) is too large. The serial must lie within the first 0x80 bytes so a copied object carries the same serial (= the same texture).
// Of the layout only the two values the replay layer needs are stored (total storage / bytes per layer, u32 is enough); the rest is recomputed from d (nvn_tex_layout).
typedef struct {
    uint32_t magic; nvn_texdesc d; uint32_t size, layer_size; uint8_t has_layout, layout[8];
    uint8_t *mem; pool_t *pool; int64_t off;
    uint64_t serial;                     // Initialization serial: the replay layer uses it to find the MTLTexture in the host table (the game may copy the object by value, so object pointers cannot be stored)
} tex_t;                                                                                     FITS(tex_t, NVNtexture);
_Static_assert(sizeof(tex_t) <= 0x80, "tex_t exceeds this SDK's actual NVNtexture size 0x80");
// NVNtextureView is at most 0x10 bytes in this SDK: Unity keeps two views 0x10 apart on its stack (main+0x9c35ec / +0x9c361c), and a view right before a
// staging NVNbuffer (main+0x9c7f40: view at sp+0x20, buffer at sp+0x30). The earlier 0x1c-byte view_t overran the next local on every SetDefaults
// (that NVNbuffer lost its memory pool pointer's low half; Unity then crashed releasing the upload memory of the first video frame).
// Packed to 10 bytes (the size proven safe in both games): levels and targets fit 4 bits (at most 15 levels, targets 0..10), layers and formats 16 bits,
// the swizzle 4 × 3 bits (NVNtextureSwizzle 0..5) in what is left.
typedef struct {
    uint8_t set_levels : 1, set_layers : 1, set_format : 1, set_target : 1, set_swz : 1, swz_a : 3;
    uint8_t base_level : 4, nlevels : 4;
    uint8_t target : 4, swz_r : 3;
    uint8_t swz_g : 3, swz_b : 3;
    uint16_t min_layer, nlayers, format;
} view_t;
_Static_assert(sizeof(view_t) == 10, "view_t must stay 10 bytes (see above)");
FITS(view_t, NVNtextureView);

// Sampler parameters (one copy shared by builder and object)
typedef struct { uint8_t minf, magf, ws, wt, wr, cmp_mode, cmp_func, reduction; float lod_min, lod_max, lod_bias, aniso, border[4]; } samp_par;   // Enum values are all < 256
typedef struct { NVNdevice *dev; samp_par p; } samp_builder_t;                                FITS(samp_builder_t, NVNsamplerBuilder);
typedef struct { uint32_t magic; samp_par p; } samp_t;                                        FITS(samp_t, NVNsampler);

// key[i]: first 8 bytes of the sha256 of stage i's control section, computed at SetShaders -- NVN only requires the control section to be valid during the SetShaders call; Unity frees / reuses that memory right after,
// so reading it later at draw time in the replay layer reads other data (D2R's control sections stay in its shader package, which is why this used to happen to work)
// (Nothing more fits here: a game may allocate NVNprogram smaller than the header's 0xC0, lordran-native 94a6307 saw it in Mario, and a larger prog_t
// writes into the next object. The functional keys of plan item 169 live in a side table by serial: nvn_mtl.m mtl_prog_fkeys)
typedef struct { uint32_t magic, nstage; uint64_t serial; uint8_t key[6][8]; uint8_t kstage[6]; } prog_t;     FITS(prog_t, NVNprogram);   // serial: table key for the replay layer's resolved result

typedef struct { uint32_t magic, fenced; uint64_t fence; } sync_t;                            FITS(sync_t, NVNsync);
// A sync's fence is published value first, then the flag (release); a waiter on another thread reads the flag (acquire), then the value. Flag first,
// a waiter between the two stores saw a fenced sync with fence 0 and reported ALREADY_SIGNALED early (GirlNet f2faa5f; unit test tests/t_sync_order.c)
static inline void sync_fence_store(sync_t *s, uint64_t fence) {
    __atomic_store_n(&s->fence, fence, __ATOMIC_RELAXED); __atomic_store_n(&s->fenced, 1, __ATOMIC_RELEASE);
}
static inline int sync_fence_load(const sync_t *s, uint64_t *fence) {   // 0: never fenced
    if (!__atomic_load_n(&s->fenced, __ATOMIC_ACQUIRE)) return 0;
    *fence = __atomic_load_n(&s->fence, __ATOMIC_RELAXED); return 1;
}
typedef struct { const pool_t *pool; int64_t off; } ev_builder_t;                             FITS(ev_builder_t, NVNeventBuilder);
typedef struct { uint32_t magic; volatile uint32_t *val; } ev_t;                              FITS(ev_t, NVNevent);

typedef struct { NVNdevice *dev; void *native; int32_t ntex, interval; NVNtexture *tex[4]; int32_t nactive; } win_builder_t;   // nactive: how many leading textures are cycled through (0 = all)
FITS(win_builder_t, NVNwindowBuilder);
// avail[i]: time at which swapchain image i can be acquired again (ns, monotonic clock) = its display time + one present period; pace: target time of this window's present pacer
typedef struct { uint32_t magic; void *native; int32_t ntex, interval, next, crop[4]; NVNtexture *tex[4]; uint64_t avail[4], pace, ticket[4]; int32_t nactive; } win_t;
FITS(win_t, NVNwindow);

// Command buffer: commands are written into the command memory given by the game (AddCommandMemory), handle = segment start address; when it runs out, the game is called back for more memory
typedef struct {
    uint32_t magic, recording;
    uint8_t *cur;                        // Write pointer of the current command memory segment
    uint64_t guest_flags;                // +0x10 belongs to the game: Tears of the Kingdom's NVN 55 inline wrappers (main 0xba70 and 664 more) store a byte here before every call,
                                         // also with their inline path off (it is while the SDK's nvnPrivate0, a .bss word, stays 0, as here). It was end's low byte: segments ended up to 255 bytes early
    uint8_t *end;                        // End of the current command memory segment
    uint8_t *begin;                      // BEGIN record of this recording
    PFNNVNCOMMANDBUFFERMEMORYCALLBACKPROC cb; void *cb_data;
    NVNdevice *dev;
    uint64_t used;                       // Record bytes written since BeginRecording, over all segments, and the JUMPs linking them (GetCommandMemoryUsed)
    uint8_t cb_off;                      // The game turned the out-of-command-memory callback off (SetCommandMemoryCallbackEnabled)
} cmd_t;                                                                                     FITS(cmd_t, NVNcommandBuffer);
_Static_assert(__builtin_offsetof(cmd_t, guest_flags) == 0x10, "the game writes cmd_t + 0x10");

// ---------- State objects (defaults follow the NVN / GL defaults) ----------
typedef struct { uint32_t blend_en : 8, logic_op : 4, alpha_func : 4; } color_st;            FITS(color_st, NVNcolorState);
typedef struct { uint32_t mask; } chmask_st;            /* 4 bits per target: r=1 g=2 b=4 a=8, bit set = write */ FITS(chmask_st, NVNchannelMaskState);
typedef struct { uint64_t target : 3, src_rgb : 7, dst_rgb : 7, src_a : 7, dst_a : 7, eq_rgb : 3, eq_a : 3; } blend_st;
FITS(blend_st, NVNblendState);
typedef struct { uint8_t enable, samples, a2c, a2c_dither, raster_samples, cov_mod, cov2color_en, cov2color_out, sl_en, sl_grid; } ms_st;
FITS(ms_st, NVNmultisampleState);
typedef struct { uint32_t cull : 2, front : 1, mode : 2, offset_en : 3; } poly_st;           FITS(poly_st, NVNpolygonState);
typedef struct {
    uint64_t dt : 1, dw : 1, df : 4, st : 1, sf_f : 4, sf_b : 4,
             fail_f : 4, zfail_f : 4, zpass_f : 4, fail_b : 4, zfail_b : 4, zpass_b : 4;
} ds_st;                                                                                     FITS(ds_st, NVNdepthStencilState);
typedef struct { uint32_t fmt : 8, offset : 19, stream : 5; } va_st;                         FITS(va_st, NVNvertexAttribState);
typedef struct { uint32_t stride, divisor; } vs_st;                                          FITS(vs_st, NVNvertexStreamState);

// ---------- Command records: {op, size (including header, aligned to 8)} + payload ----------
typedef struct { uint32_t op, size; } op_hdr;
enum {
    OP_END, OP_JUMP, OP_BEGIN, OP_CALL,
    OP_SIGNAL_EVENT, OP_REPORT_COUNTER, OP_COPY_B2B, OP_UPDATE_UB,                 // CPU-visible side effects
    OP_SET_RT, OP_CLEAR_COLOR, OP_CLEAR_DS, OP_VIEWPORTS, OP_SCISSOR, OP_DEPTH_RANGE,
    OP_BIND_PROGRAM, OP_BIND_STATE, OP_BIND_VATTR, OP_BIND_VSTREAM, OP_BIND_VBUF,
    OP_BIND_UBO, OP_BIND_SSBO, OP_BIND_TEX, OP_BIND_SAMP,
    OP_STENCIL, OP_POLY_OFFSET, OP_DRAW, OP_DRAW_IDX, OP_DISPATCH, OP_BARRIER,
    OP_SET_TEX_POOL, OP_SET_SAMP_POOL, OP_COPY_B2T, OP_COPY_STRIDE, OP_BLEND_COLOR, OP_COPY_T2B, OP_BIND_IMG, OP_COPY_T2T, OP_RESET_COUNTER, OP_CLEAR_TEX, OP_DEPTH_CLAMP, OP_COPY_IMAGE_STRIDE, OP_RENDER_ENABLE, OP_PRIM_RESTART, OP_FENCE_SYNC, OP_DEPTH_BOUNDS, OP_RASTER_DISCARD, OP_COUNT_
};
// Payload (immediately follows op_hdr)
typedef struct { int32_t n; const tex_t *color[8]; view_t cview[8]; uint8_t has_cview[8]; const tex_t *depth; view_t dview; uint8_t has_dview; } p_set_rt;
typedef struct { int32_t index, mask; float rgba[4]; } p_clear_color;
typedef struct { int32_t mode; uint64_t counters; } p_render_enable;   // mode 0 off, 1 on, 2 render if the two counters are equal, 3 if not equal (SetRenderEnable / Conditional)
typedef struct { float depth; int32_t depth_mask, stencil, stencil_mask; } p_clear_ds;
typedef struct { int32_t first, n; float v[16][6]; } p_viewports;          // x, y, w, h, near, far (near and far are overridden by DEPTH_RANGE)
typedef struct { int32_t x, y, w, h; } p_scissor;
typedef struct { float n, f; } p_depth_range;
typedef struct { int32_t stages; uint64_t shader[6]; } p_bind_program;   // stage bits; each stage's shader key, 0: none
typedef enum { STATE_BLEND, STATE_COLOR, STATE_CHANNEL_MASK, STATE_MULTISAMPLE, STATE_POLYGON, STATE_DEPTH_STENCIL, STATE_ALPHA_REF } state_kind;
typedef struct { state_kind kind; uint8_t bytes[0x18]; } p_bind_state;
typedef struct { int32_t first, n; uint32_t st[16]; } p_bind_vattr;
typedef struct { int32_t first, n; vs_st st[16]; } p_bind_vstream;
typedef struct { int32_t first, n; NVNbufferRange r[16]; } p_bind_vbuf;
typedef struct { int32_t stage, index; uint64_t addr, size; } p_bind_buf;  // UBO / SSBO
typedef struct { int32_t stage, first, n; uint64_t src; uint64_t h[32]; } p_bind_handles;   // src: where the handles are when the list runs (a deferred binding); 0: in h
typedef enum { STENCIL_VALUE_MASK, STENCIL_WRITE_MASK, STENCIL_REF } stencil_field;
typedef struct { stencil_field field; int32_t face; uint32_t value; } p_stencil;   // face: NVNface bits
typedef struct { float factor, units, clamp; } p_poly_offset;
typedef struct { int32_t prim, first, count, instances, base_instance; } p_draw;   // instances 0 is read as 1
typedef struct { int32_t prim, itype, count, base_vertex, base_instance, instances; uint64_t ibuf; } p_draw_idx;
typedef struct { int32_t x, y, z; uint64_t caller; } p_dispatch;   // caller: return address of the game call site (to locate the dispatcher)
typedef struct { const dpool_t *pool; } p_set_pool;
typedef struct { uint64_t src; const tex_t *tex; view_t view; uint8_t has_view; NVNcopyRegion r; int32_t flags; } p_copy_b2t;
typedef struct { const tex_t *src, *dst; view_t sv, dv; uint8_t has_sv, has_dv; NVNcopyRegion sr, dr; int32_t flags; } p_copy_t2t;   // Reused for T2B: src stores the destination buffer address
typedef struct { const tex_t *tex; view_t view; uint8_t has_view, is_uint; NVNcopyRegion r; int32_t mask; union { float f[4]; uint32_t u[4]; } c; } p_clear_tex;
typedef struct { int64_t stride; } p_copy_stride;
typedef struct { float rgba[4]; } p_blend_color;
typedef struct { int32_t enable; } p_depth_clamp;
typedef struct { int32_t enable; float lo, hi; } p_depth_bounds;   // SetDepthBounds: stored depths outside [lo, hi] are discarded (plan item 64c)
typedef struct { int32_t enable; uint32_t index; } p_prim_restart;   // SetPrimitiveRestart   // 1 = depth clamp (fragments beyond the near / far planes are kept at the boundary depth, Metal DepthClipModeClamp)

void nvn_exec(const uint8_t *list);   // replays a command list into the submission (core/exec.c)
// New serial (> 0, globally increasing)
uint64_t nvn_new_serial(void);
