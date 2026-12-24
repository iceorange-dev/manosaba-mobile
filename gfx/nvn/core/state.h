// The replay's state: S what draws use, R the render targets with the clears waiting for the next pass
#pragma once
#include "../nvn_obj.h"
#include "core.h"


typedef struct {
    uint64_t shader[STAGES];                   // the shader key bound to each stage; 0: none
    blend_st blend[8]; color_st color; chmask_st chmask; ms_st ms; poly_st poly; ds_st ds;
    va_st attr[16]; int nattr;
    vs_st stream[16]; NVNbufferRange vbuf[16];
    p_bind_buf ubo[STAGES][16], ssbo[STAGES][16];
    uint64_t tex[STAGES][128], samp[STAGES][128], img[STAGES][32];
    uint32_t stencil_read[2], stencil_write[2], stencil_ref[2];
    p_poly_offset offset;
    bool has_viewport; p_scissor viewport; float depth_range[2];
    bool depth_clamp, discard;
} draw_state;

typedef struct {
    p_set_rt rt; bool set;
    bool clear_color[8], clear_depth, clear_stencil;
    float color[8][4], depth; uint32_t stencil;
    bool has_scissor; p_scissor scissor;
} target_state;

extern draw_state S;
extern target_state R;

void st_reset(void);
void st_apply(const command *c);   // the commands that set state
// Whether the scissor covers the whole of an attachment
bool st_scissor_covers(const tex_t *t, const view_t *view, bool has_view);
