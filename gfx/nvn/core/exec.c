// The replay: a submission's command lists in order, each command to the state (state.c) or to the backend (nvn_backend.h)
#include "../nvn_backend.h"
#include "state.h"

static void set_targets(const p_set_rt *r) {
    if (R.set && !memcmp(&R.rt, r, sizeof *r)) return;   // set again: the pass goes on, or its clears still wait
    nvn_be_pass_end();
    R.rt = *r; R.set = true;
}

static void clear_color(const p_clear_color *c) {
    if (c->index < 0 || c->index >= R.rt.n || !R.rt.color[c->index]) { RED_ONCE("colour clear of target %d, which is not set", c->index); return; }
    if (c->mask != 0xf || !st_scissor_covers(R.rt.color[c->index], &R.rt.cview[c->index], R.rt.has_cview[c->index])) { nvn_be_clear_rect(c, NULL); return; }
    if (nvn_be_pass_open()) nvn_be_pass_end();
    R.clear_color[c->index] = true; memcpy(R.color[c->index], c->rgba, sizeof c->rgba);
}

static void clear_depth_stencil(const p_clear_ds *c) {
    if (!R.rt.depth) return;
    bool stencil = c->stencil_mask & 255;
    if ((stencil && (c->stencil_mask & 255) != 255) || !st_scissor_covers(R.rt.depth, &R.rt.dview, R.rt.has_dview)) { nvn_be_clear_rect(NULL, c); return; }
    if (nvn_be_pass_open()) nvn_be_pass_end();
    if (c->depth_mask) { R.clear_depth = true; R.depth = c->depth; }
    if (stencil) { R.clear_stencil = true; R.stencil = (uint32_t)c->stencil; }
}

static bool draws(void) {
    if (S.discard) return false;
    if (S.shader[STAGE_VERTEX]) return true;
    RED_ONCE("a draw with no program bound"); return false;
}

static void exec_list(const command *c, int depth) {
    if (depth > 64) { RED_ONCE("command lists called 64 deep"); return; }
    while (c->op != OP_END) {
        switch (c->op) {
        case OP_END: break;
        case OP_JUMP: c = c->list; continue;
        case OP_CALL: exec_list(c->list, depth + 1); break;
        case OP_SET_RT: set_targets(&c->set_rt); break;
        case OP_CLEAR_COLOR: clear_color(&c->clear_color); break;
        case OP_CLEAR_DS: clear_depth_stencil(&c->clear_ds); break;
        case OP_DRAW: if (draws()) nvn_be_draw(&c->draw, NULL); break;
        case OP_DRAW_IDX: if (draws()) nvn_be_draw(NULL, &c->draw_idx); break;
        case OP_DISPATCH: nvn_be_dispatch(&c->dispatch); break;
        case OP_COPY_B2B: nvn_be_copy_b2b(c->copy_b2b.src, c->copy_b2b.dst, c->copy_b2b.size); break;
        case OP_UPDATE_UB: nvn_be_update_ub(c->update_ub.data, c->update_ub.dst, c->update_ub.size); break;
        case OP_COPY_B2T: nvn_be_copy_b2t(&c->copy_b2t); break;
        case OP_COPY_T2B: nvn_be_copy_t2b(&c->copy_b2t); break;
        case OP_COPY_T2T: nvn_be_copy_t2t(&c->copy_t2t); break;
        case OP_REPORT_COUNTER: nvn_be_report_counter(c->counter); break;
        case OP_SCISSOR: case OP_VIEWPORT: case OP_DEPTH_RANGE: case OP_BIND_PROGRAM: case OP_BIND_BLEND: case OP_BIND_COLOR: case OP_BIND_CHANNEL_MASK:
        case OP_BIND_MULTISAMPLE: case OP_BIND_POLYGON: case OP_BIND_DEPTH_STENCIL: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF: case OP_BIND_UBO:
        case OP_BIND_SSBO: case OP_BIND_TEX: case OP_BIND_SAMP: case OP_BIND_IMG: case OP_STENCIL: case OP_POLY_OFFSET: case OP_DEPTH_CLAMP:
        case OP_RASTER_DISCARD: st_apply(c); break;
        }
        c = (const command *)((const uint8_t *)c + c->size);
    }
}

void nvn_exec(const command *list) {
    static bool started; if (!started) { started = true; st_reset(); }
    exec_list(list, 0);
}
