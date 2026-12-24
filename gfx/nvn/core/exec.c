// The replay: a submission's command lists in order, each command to the state (state.c) or to the backend (nvn_backend.h)
#include "../nvn_backend.h"
#include "state.h"
#include <string.h>

static void set_targets(const p_set_rt *r) {
    if (R.set && !memcmp(&R.rt, r, sizeof *r)) return;   // set again: the pass goes on, or its clears still wait
    nvn_be_pass_end();
    R.rt = *r; R.set = true;
}

static void clear_color(const p_clear_color *c) {
    if (S.render_off) return;
    if (c->index < 0 || c->index >= R.rt.n || !R.rt.color[c->index]) { RED_ONCE("colour clear of target %d, which is not set", c->index); return; }
    if (c->mask != 0xf || !st_scissor_covers(R.rt.color[c->index], &R.rt.cview[c->index], R.rt.has_cview[c->index])) { nvn_be_clear_rect(c, NULL); return; }
    if (nvn_be_pass_open()) nvn_be_pass_end();
    R.clear_color[c->index] = true; memcpy(R.color[c->index], c->rgba, sizeof c->rgba);
}

static void clear_depth_stencil(const p_clear_ds *c) {
    if (S.render_off || !R.rt.depth) return;
    bool stencil = c->stencil_mask & 255;
    if ((stencil && (c->stencil_mask & 255) != 255) || !st_scissor_covers(R.rt.depth, &R.rt.dview, R.rt.has_dview)) { nvn_be_clear_rect(NULL, c); return; }
    if (nvn_be_pass_open()) nvn_be_pass_end();
    if (c->depth_mask) { R.clear_depth = true; R.depth = c->depth; }
    if (stencil) { R.clear_stencil = true; R.stencil = (uint32_t)c->stencil; }
}

static bool draws(void) {
    if (S.render_off || S.discard) return false;
    if (S.shader[STAGE_VERTEX]) return true;
    RED_ONCE("a draw with no program bound"); return false;
}

static const void *pointer_at(const void *p) { const void *v; memcpy(&v, p, sizeof v); return v; }

static void exec_list(const uint8_t *p, int depth) {
    if (depth > 64) { RED_ONCE("command lists called 64 deep"); return; }
    for (;;) {
        op_hdr h; memcpy(&h, p, sizeof h); const uint8_t *a = p + sizeof h;
        switch (h.op) {
        case OP_END: return;
        case OP_BEGIN: case OP_BARRIER: break;   // (both backends order what a later pass or copy reads)
        case OP_JUMP: p = pointer_at(a); continue;
        case OP_CALL: exec_list(pointer_at(a), depth + 1); break;
        case OP_SET_RT: set_targets((const p_set_rt *)a); break;
        case OP_CLEAR_COLOR: clear_color((const p_clear_color *)a); break;
        case OP_CLEAR_DS: clear_depth_stencil((const p_clear_ds *)a); break;
        case OP_DRAW: if (draws()) nvn_be_draw((const p_draw *)a, NULL); break;
        case OP_DRAW_IDX: if (draws()) nvn_be_draw(NULL, (const p_draw_idx *)a); break;
        case OP_DISPATCH: nvn_be_dispatch((const p_dispatch *)a); break;
        case OP_COPY_B2B: { uint64_t v[3]; memcpy(v, a, sizeof v); nvn_be_copy_b2b(v[0], v[1], v[2]); break; }
        case OP_UPDATE_UB: { uint64_t v[2]; memcpy(v, a, sizeof v); nvn_be_update_ub(a + sizeof v, v[0], v[1]); break; }
        case OP_COPY_B2T: nvn_be_copy_b2t((const p_copy_b2t *)a); break;
        case OP_COPY_T2B: nvn_be_copy_t2b((const p_copy_b2t *)a); break;
        case OP_COPY_T2T: nvn_be_copy_t2t((const p_copy_t2t *)a); break;
        case OP_CLEAR_TEX: RED_ONCE("ClearTexture is not modelled"); break;
        case OP_FENCE_SYNC: sync_fence_store((sync_t *)(uintptr_t)pointer_at(a), nvn_be_sub_fence()); break;
        case OP_SIGNAL_EVENT: { uint32_t v[2]; memcpy(v, a + 8, sizeof v); nvn_be_signal_event((volatile uint32_t *)(uintptr_t)pointer_at(a), v[0], v[1]); break; }
        case OP_REPORT_COUNTER: { uint64_t v[2]; memcpy(v, a, sizeof v); nvn_be_report_counter(v[1]); break; }
        case OP_RESET_COUNTER: break;
        default: st_apply(h.op, a); break;
        }
        p += h.size;
    }
}

void nvn_exec(const uint8_t *list) {
    static bool started; if (!started) { started = true; st_reset(); }
    exec_list(list, 0);
}
