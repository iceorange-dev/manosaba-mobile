#include "state.h"
#include <string.h>

draw_state S;
target_state R;

void st_reset(void) {
    S = (draw_state){
        .chmask.mask = 0xffffffffu,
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

static void bind_buffer(p_bind_buf slots[STAGES][16], const p_bind_buf *b) {
    if (b->stage < STAGES && b->index < 16) slots[b->stage][b->index] = *b; else RED_ONCE("buffer binding out of range: stage %d slot %d", b->stage, b->index);
}

static void bind_handle(uint64_t *slots, int room, const p_bind_handle *b) {   // slots: stage 0's, `room` a stage
    if (b->stage < STAGES && b->index < room) slots[b->stage * room + b->index] = b->handle; else RED_ONCE("handle binding out of range: stage %d slot %d", b->stage, b->index);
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

void st_apply(const command *c) {
    switch (c->op) {
    case OP_SCISSOR: R.scissor = c->scissor; R.has_scissor = true; break;
    case OP_VIEWPORT: S.viewport = c->viewport; S.has_viewport = true; break;
    case OP_DEPTH_RANGE: memcpy(S.depth_range, c->depth_range, sizeof S.depth_range); break;
    case OP_BIND_PROGRAM: bind_program(&c->program); break;
    case OP_BIND_BLEND: S.blend[c->blend.target] = c->blend; break;
    case OP_BIND_COLOR: S.color = c->color; break;
    case OP_BIND_CHANNEL_MASK: S.chmask = c->channel_mask; break;
    case OP_BIND_MULTISAMPLE: S.ms = c->multisample; break;
    case OP_BIND_POLYGON: S.poly = c->polygon; break;
    case OP_BIND_DEPTH_STENCIL: S.ds = c->depth_stencil; break;
    case OP_BIND_VATTR: memcpy(S.attr, c->vattr.st, sizeof *c->vattr.st * (size_t)c->vattr.n); S.nattr = c->vattr.n; break;
    case OP_BIND_VSTREAM: memcpy(S.stream, c->vstream.st, sizeof *c->vstream.st * (size_t)c->vstream.n); break;
    case OP_BIND_VBUF: memcpy(&S.vbuf[c->vbuf.first], c->vbuf.r, sizeof *c->vbuf.r * (size_t)c->vbuf.n); break;
    case OP_BIND_UBO: bind_buffer(S.ubo, &c->buffer); break;
    case OP_BIND_SSBO: bind_buffer(S.ssbo, &c->buffer); break;
    case OP_BIND_TEX: bind_handle(S.tex[0], 128, &c->handle); break;
    case OP_BIND_SAMP: bind_handle(S.samp[0], 128, &c->handle); break;
    case OP_BIND_IMG: bind_handle(S.img[0], 32, &c->handle); break;
    case OP_STENCIL: set_stencil(&c->stencil); break;
    case OP_POLY_OFFSET: S.offset = c->poly_offset; break;
    case OP_DEPTH_CLAMP: S.depth_clamp = c->on; break;
    case OP_RASTER_DISCARD: S.discard = c->on; break;
    case OP_END: case OP_JUMP: case OP_CALL: case OP_SET_RT: case OP_CLEAR_COLOR: case OP_CLEAR_DS: case OP_DRAW: case OP_DRAW_IDX: case OP_DISPATCH: case OP_COPY_B2B:
    case OP_UPDATE_UB: case OP_COPY_B2T: case OP_COPY_T2B: case OP_COPY_T2T: case OP_REPORT_COUNTER: break;   // exec.c's
    }
}

bool st_scissor_covers(const tex_t *t, const view_t *view, bool has_view) {
    if (!R.has_scissor) return true;
    unsigned level = has_view && view->set_levels ? view->base_level : 0;
    int64_t w = t->d.width >> level ?: 1, h = t->d.height >> level ?: 1; const p_scissor *s = &R.scissor;
    return s->x <= 0 && s->y <= 0 && (int64_t)s->x + s->w >= w && (int64_t)s->y + s->h >= h;
}
