// The NVN objects as the host keeps them, in the memory the game gives each, and the commands of a command list. nvn.h's sizes are from an older NVN and
// too large for some; what manosaba 2.0.4b's Unity really leaves for each object (the next local or field after it, or its allocation):
//   TextureView 0x10, Texture 0x80, TextureBuilder 0x80, Buffer 0x30, BufferBuilder 0x40, MemoryPool 0x100, MemoryPoolBuilder 0x40, TexturePool / SamplerPool 0x20,
//   Sampler 0x40, SamplerBuilder 0x40, Program 0x1a0, CommandBuffer 0xa0, Sync 0x48, Queue 0x2000, Window 0x180, WindowBuilder 0x40, DeviceBuilder 0x40,
//   BlendState 8, ColorState 4, ChannelMaskState 4, MultisampleState 0x1c, PolygonState 4, VertexAttribState 4, VertexStreamState 0x10
// A struct here must not grow past these: the game keeps other data right after the object.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "nvn.h"
#include "nvn_tex.h"

enum { STAGE_VERTEX = 0, STAGE_PIXEL = 1, STAGE_COMPUTE = 5, STAGES = 6 };

#define MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define FITS(T, room) _Static_assert(sizeof(T) <= (room), #T " is larger than what the game leaves for it")

typedef struct { int32_t flags; } dev_builder_t;                                             FITS(dev_builder_t, 0x40);
typedef struct { uint32_t magic; int32_t flags; NVNwindowOriginMode origin; } dev_t_;        FITS(dev_t_, sizeof(NVNdevice));
typedef struct { uint32_t magic; } queue_t;                                                  FITS(queue_t, 0x2000);
typedef struct { NVNdevice *dev; void *mem; uint64_t size; int32_t flags; } pool_builder_t;  FITS(pool_builder_t, 0x40);
typedef struct { uint32_t magic; int32_t flags; uint8_t *mem; uint64_t size; } pool_t;       FITS(pool_t, 0x100);
typedef struct { NVNdevice *dev; pool_t *pool; int64_t off; uint64_t size; } buf_builder_t;  FITS(buf_builder_t, 0x40);
typedef struct { uint32_t magic; pool_t *pool; int64_t off; uint64_t size; uint8_t *mem; } buf_t;   FITS(buf_t, 0x30);

typedef struct { NVNdevice *dev; nvn_texdesc d; pool_t *pool; int64_t off; bool has_layout; } tex_builder_t;   FITS(tex_builder_t, 0x80);
typedef struct {                         // copied by value by Unity
    uint32_t magic; nvn_texdesc d; uint32_t size, layer_size; bool has_layout;   // has_layout: a packaged texture, its texels in place
    uint8_t *mem; pool_t *pool; int64_t off;
    uint64_t serial;                     // of its initialization: another picture may come to the same memory
} tex_t;                                                                                     FITS(tex_t, 0x80);
typedef struct {                         // 10 bytes, a size proven safe: Unity keeps other locals right after its views
    uint8_t set_levels : 1, set_layers : 1, set_format : 1, set_swz : 1, swz_a : 3;
    uint8_t base_level : 4, nlevels : 4;
    uint8_t swz_r : 3, swz_g : 3;
    uint8_t swz_b : 3;
    uint16_t min_layer, nlayers, format;
} view_t;
_Static_assert(sizeof(view_t) == 10, "view_t must stay 10 bytes");

typedef struct { uint8_t minf, magf, ws, wt, wr, cmp_mode, cmp_func; float lod_bias, aniso; } samp_par;
typedef struct { NVNdevice *dev; samp_par p; } samp_builder_t;                               FITS(samp_builder_t, 0x40);
typedef struct { uint32_t magic; samp_par p; } samp_t;                                       FITS(samp_t, 0x40);
typedef struct { uint32_t magic, nstage; uint8_t key[6][8], kstage[6]; } prog_t;             FITS(prog_t, 0x60);   // must not grow: a game may allocate less than nvn.h says

typedef struct { uint32_t magic, fenced; uint64_t fence; } sync_t;                           FITS(sync_t, 0x48);
// The fence, then the flag: a thread that sees the flag has the fence too (tests/t_sync_order.c)
static inline void sync_fence_store(sync_t *s, uint64_t fence) { __atomic_store_n(&s->fence, fence, __ATOMIC_RELAXED); __atomic_store_n(&s->fenced, 1, __ATOMIC_RELEASE); }
static inline bool sync_fence_load(const sync_t *s, uint64_t *fence) {   // false: never fenced
    if (!__atomic_load_n(&s->fenced, __ATOMIC_ACQUIRE)) return false;
    *fence = __atomic_load_n(&s->fence, __ATOMIC_RELAXED); return true;
}

typedef struct { NVNdevice *dev; void *native; int32_t ntex, interval; NVNtexture *tex[4]; int32_t nactive; } win_builder_t;   FITS(win_builder_t, 0x40);
typedef struct {
    uint32_t magic; int32_t ntex, nactive, interval, next, crop[4]; NVNtexture *tex[4];
    uint64_t avail[4], ticket[4], pace;  // per texture: when it can be acquired again (ns), its last present; the time the last frame was due
} win_t;                                                                                     FITS(win_t, 0x180);
typedef struct {
    uint32_t magic, recording; uint8_t *cur, *end, *begin;   // the segment of command memory written to; begin: the list's first command
    PFNNVNCOMMANDBUFFERMEMORYCALLBACKPROC cb; void *cb_data; NVNdevice *dev;
} cmd_t;                                                                                     FITS(cmd_t, 0xa0);

// ---------- State objects ----------
typedef struct { uint32_t blend_en; } color_st;                                              FITS(color_st, 4);     // a bit for each target
typedef struct { uint32_t mask; } chmask_st;                                                 FITS(chmask_st, 4);    // four bits for each target, red first; set: written
typedef struct { uint64_t target : 3, src_rgb : 7, dst_rgb : 7, src_a : 7, dst_a : 7, eq_rgb : 3, eq_a : 3; } blend_st;   FITS(blend_st, 8);
typedef struct { uint32_t a2c; } ms_st;                                                      FITS(ms_st, 0x1c);     // alpha to coverage
typedef struct { uint32_t cull : 2, front : 1, mode : 2, offset_en : 3; } poly_st;           FITS(poly_st, 4);
typedef struct { uint64_t dt : 1, dw : 1, df : 4, st : 1, sf_f : 4, sf_b : 4, fail_f : 4, zfail_f : 4, zpass_f : 4, fail_b : 4, zfail_b : 4, zpass_b : 4; } ds_st;   FITS(ds_st, 8);
typedef struct { uint32_t fmt : 8, offset : 19, stream : 5; } va_st;                         FITS(va_st, 4);
typedef struct { uint32_t stride, divisor; } vs_st;                                          FITS(vs_st, 0x10);

// ---------- Commands: what a command list holds, one after another ----------
typedef struct { int32_t n; const tex_t *color[8]; view_t cview[8]; uint8_t has_cview[8]; const tex_t *depth; view_t dview; uint8_t has_dview; } p_set_rt;
typedef struct { int32_t index, mask; float rgba[4]; } p_clear_color;
typedef struct { float depth; int32_t depth_mask, stencil, stencil_mask; } p_clear_ds;
typedef struct { int32_t x, y, w, h; } p_scissor;
typedef struct { int32_t stages; uint64_t shader[6]; } p_bind_program;     // stage bits; each stage's shader key, 0: none
typedef struct { int32_t n; va_st st[16]; } p_bind_vattr;
typedef struct { int32_t n; vs_st st[16]; } p_bind_vstream;
typedef struct { int32_t first, n; NVNbufferRange r[16]; } p_bind_vbuf;
typedef struct { int32_t stage, index; uint64_t addr, size; } p_bind_buf;
typedef struct { int32_t stage, index; uint64_t handle; } p_bind_handle;
typedef enum { STENCIL_VALUE_MASK, STENCIL_WRITE_MASK, STENCIL_REF } stencil_field;
typedef struct { stencil_field field; int32_t face; uint32_t value; } p_stencil;   // face: NVNface bits
typedef struct { float factor, units, clamp; } p_poly_offset;
typedef struct { int32_t prim, first, count, instances, base_instance; } p_draw;   // instances 0 is read as 1
typedef struct { int32_t prim, itype, count, base_vertex, base_instance, instances; uint64_t ibuf; } p_draw_idx;
typedef struct { int32_t x, y, z; } p_dispatch;
typedef struct { uint64_t src, dst, size; } p_copy_b2b;
typedef struct { uint64_t dst, size; uint8_t data[]; } p_update_ub;
typedef struct { uint64_t src; const tex_t *tex; view_t view; uint8_t has_view; NVNcopyRegion r; } p_copy_b2t;   // for both directions: src is the buffer
typedef struct { const tex_t *src, *dst; view_t sv, dv; uint8_t has_sv, has_dv; NVNcopyRegion sr, dr; } p_copy_t2t;

typedef enum {
    OP_END, OP_JUMP, OP_CALL, OP_SET_RT, OP_CLEAR_COLOR, OP_CLEAR_DS, OP_DRAW, OP_DRAW_IDX, OP_DISPATCH, OP_COPY_B2B, OP_UPDATE_UB, OP_COPY_B2T, OP_COPY_T2B, OP_COPY_T2T, OP_REPORT_COUNTER,
    OP_SCISSOR, OP_VIEWPORT, OP_DEPTH_RANGE, OP_BIND_PROGRAM, OP_BIND_BLEND, OP_BIND_COLOR, OP_BIND_CHANNEL_MASK, OP_BIND_MULTISAMPLE, OP_BIND_POLYGON, OP_BIND_DEPTH_STENCIL,
    OP_BIND_VATTR, OP_BIND_VSTREAM, OP_BIND_VBUF, OP_BIND_UBO, OP_BIND_SSBO, OP_BIND_TEX, OP_BIND_SAMP, OP_BIND_IMG, OP_STENCIL, OP_POLY_OFFSET, OP_DEPTH_CLAMP, OP_RASTER_DISCARD,
} op_kind;
typedef struct {
    op_kind op; uint32_t size;                                             // size: to the next command
    union {
        const void *list;                                                  // JUMP, CALL
        p_set_rt set_rt; p_clear_color clear_color; p_clear_ds clear_ds; p_draw draw; p_draw_idx draw_idx; p_dispatch dispatch;
        p_copy_b2b copy_b2b; p_update_ub update_ub; p_copy_b2t copy_b2t; p_copy_t2t copy_t2t;   // copy_b2t: COPY_T2B too
        uint64_t counter; p_scissor scissor, viewport; float depth_range[2]; p_bind_program program;
        blend_st blend; color_st color; chmask_st channel_mask; ms_st multisample; poly_st polygon; ds_st depth_stencil;
        p_bind_vattr vattr; p_bind_vstream vstream; p_bind_vbuf vbuf; p_bind_buf buffer; p_bind_handle handle;   // buffer: UBO, SSBO; handle: TEX, SAMP, IMG
        p_stencil stencil; p_poly_offset poly_offset; bool on;   // on: DEPTH_CLAMP, RASTER_DISCARD
    };
} command;

void nvn_exec(const command *list);   // replays a command list into the submission (core/exec.c)
