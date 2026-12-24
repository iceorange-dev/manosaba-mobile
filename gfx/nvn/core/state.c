#include "state.h"
#include <string.h>

draw_state S;
target_state R;

void st_reset(void) {
    S = (draw_state){
        .color = {.logic_op = NVN_LOGIC_OP_COPY, .alpha_func = NVN_ALPHA_FUNC_ALWAYS}, .chmask.mask = 0xffffffffu,
        .poly = {.cull = NVN_FACE_NONE, .front = NVN_FRONT_FACE_CCW, .mode = NVN_POLYGON_MODE_FILL},
        .ds = {.dw = 1, .df = NVN_DEPTH_FUNC_LESS, .sf_f = NVN_STENCIL_FUNC_ALWAYS, .sf_b = NVN_STENCIL_FUNC_ALWAYS,
               .fail_f = NVN_STENCIL_OP_KEEP, .zfail_f = NVN_STENCIL_OP_KEEP, .zpass_f = NVN_STENCIL_OP_KEEP,
               .fail_b = NVN_STENCIL_OP_KEEP, .zfail_b = NVN_STENCIL_OP_KEEP, .zpass_b = NVN_STENCIL_OP_KEEP},
        .stencil_read = {0xff, 0xff}, .stencil_write = {0xff, 0xff}, .depth_range = {0, 1},
    };
    for (unsigned i = 0; i < 8; i++)
        S.blend[i] = (blend_st){i, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_EQUATION_ADD, NVN_BLEND_EQUATION_ADD};
    R = (target_state){0};
}

static void bind_program(const p_bind_program *b) {
    for (int stage = 0; stage < STAGES; stage++) if (b->stages & 1 << stage) S.shader[stage] = b->shader[stage];
}

static void bind_state(const p_bind_state *b) {
    blend_st blend;
    switch (b->kind) {
    case STATE_BLEND: memcpy(&blend, b->bytes, sizeof blend); S.blend[blend.target] = blend; break;
    case STATE_COLOR: memcpy(&S.color, b->bytes, sizeof S.color); break;
    case STATE_CHANNEL_MASK: memcpy(&S.chmask, b->bytes, sizeof S.chmask); break;
    case STATE_MULTISAMPLE: memcpy(&S.ms, b->bytes, sizeof S.ms); break;
    case STATE_POLYGON: memcpy(&S.poly, b->bytes, sizeof S.poly); break;
    case STATE_DEPTH_STENCIL: memcpy(&S.ds, b->bytes, sizeof S.ds); break;
    case STATE_ALPHA_REF: break;   // no shader of the game was built with an alpha test
    }
}

static void bind_buffer(p_bind_buf slots[STAGES][16], const p_bind_buf *b) {
    if (b->stage < STAGES && b->index < 16) slots[b->stage][b->index] = *b; else RED_ONCE("buffer binding out of range: stage %d slot %d", b->stage, b->index);
}

static void bind_handles(uint64_t *slots, int room, const p_bind_handles *b) {   // slots: stage 0's, `room` a stage
    if (b->stage >= STAGES || b->first < 0 || b->first + b->n > room) { RED_ONCE("handle binding out of range: stage %d slots %d+%d", b->stage, b->first, b->n); return; }
    memcpy(slots + b->stage * room + b->first, b->src ? (const uint64_t *)(uintptr_t)b->src : b->h, 8 * (size_t)b->n);
}

static void set_stencil(const p_stencil *b) {
    for (int face = 0; face < 2; face++) {
        if (!(b->face & 1 << face)) continue;
        switch (b->field) {
        case STENCIL_VALUE_MASK: S.stencil_read[face] = b->value; break;
        case STENCIL_WRITE_MASK: S.stencil_write[face] = b->value; break;
        case STENCIL_REF: S.stencil_ref[face] = b->value; break;
        }
    }
}

void st_apply(uint32_t op, const void *a) {
    switch (op) {
    case OP_SCISSOR: R.scissor = *(const p_scissor *)a; R.has_scissor = true; break;
    case OP_BIND_PROGRAM: bind_program(a); break;
    case OP_BIND_STATE: bind_state(a); break;
    case OP_BIND_VATTR: { const p_bind_vattr *b = a; memcpy(S.attr, b->st, 4 * (size_t)b->n); S.nattr = b->n; break; }
    case OP_BIND_VSTREAM: { const p_bind_vstream *b = a; memcpy(S.stream, b->st, sizeof *b->st * (size_t)b->n); break; }
    case OP_BIND_VBUF: { const p_bind_vbuf *b = a; memcpy(&S.vbuf[b->first], b->r, sizeof *b->r * (size_t)b->n); break; }
    case OP_BIND_UBO: bind_buffer(S.ubo, a); break;
    case OP_BIND_SSBO: bind_buffer(S.ssbo, a); break;
    case OP_BIND_TEX: bind_handles(S.tex[0], 128, a); break;
    case OP_BIND_SAMP: bind_handles(S.samp[0], 128, a); break;
    case OP_BIND_IMG: bind_handles(S.img[0], 32, a); break;
    case OP_STENCIL: set_stencil(a); break;
    case OP_POLY_OFFSET: S.offset = *(const p_poly_offset *)a; break;
    case OP_VIEWPORTS: { const p_viewports *b = a; if (!b->first) { memcpy(S.viewport, b->v[0], sizeof S.viewport); S.has_viewport = true; } break; }
    case OP_DEPTH_RANGE: { const p_depth_range *b = a; S.depth_range[0] = b->n; S.depth_range[1] = b->f; break; }
    case OP_BLEND_COLOR: memcpy(S.blend_color, ((const p_blend_color *)a)->rgba, sizeof S.blend_color); break;
    case OP_DEPTH_CLAMP: S.depth_clamp = ((const p_depth_clamp *)a)->enable; break;
    case OP_RASTER_DISCARD: S.discard = *(const int32_t *)a; break;
    case OP_RENDER_ENABLE: S.render_off = ((const p_render_enable *)a)->mode == 0; break;
    case OP_COPY_STRIDE: S.row_stride = ((const p_copy_stride *)a)->stride; break;
    case OP_COPY_IMAGE_STRIDE: S.image_stride = ((const p_copy_stride *)a)->stride; break;
    case OP_SET_TEX_POOL: S.tex_base = ((const p_set_pool *)a)->pool->base; break;
    case OP_SET_SAMP_POOL: S.samp_base = ((const p_set_pool *)a)->pool->base; break;
    case OP_DEPTH_BOUNDS: if (((const p_depth_bounds *)a)->enable) RED_ONCE("depth bounds are not modelled"); break;
    case OP_PRIM_RESTART: break;   // Metal and Vulkan restart strips at the all-ones index, the only one the game sets
    default: RED_ONCE("command %u is not modelled", op); break;
    }
}

bool st_scissor_covers(const tex_t *t, const view_t *view, bool has_view) {
    if (!R.has_scissor) return true;
    unsigned level = has_view && view->set_levels ? view->base_level : 0;
    int64_t w = t->d.width >> level ?: 1, h = t->d.height >> level ?: 1; const p_scissor *s = &R.scissor;
    return s->x <= 0 && s->y <= 0 && (int64_t)s->x + s->w >= w && (int64_t)s->y + s->h >= h;
}
