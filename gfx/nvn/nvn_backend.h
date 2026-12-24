// What a graphics backend implements (gfx/nvn/metal, gfx/nvn/vk): the calls of the NVN takeover (hle_nvn.c) and of the replay (core/exec.c). All of
// them except the ones marked "any thread" come one at a time (hle/slots.inc gfx_enter).
#pragma once
#include "nvn_obj.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---------- Objects (any thread) ----------
void mtl_pool_add(const void *mem, uint64_t size);                 // a memory pool: its memory, seen by the GPU at the CPU's addresses
void mtl_pool_del(const void *mem);
bool mtl_pool_has(uint64_t addr, uint64_t len);
void mtl_tex_live(const tex_t *t);                                 // a texture object was initialized over t's storage
void mtl_tex_release(const tex_t *t);                              // ... finalized; commands already recorded may still use it
void mtl_tex_written(const tex_t *t);                              // the CPU wrote t's storage
void mtl_reg_tex(int id, const tex_t *t, const view_t *view);      // descriptor pool entries
void mtl_reg_samp(int id, const samp_par *p);

// ---------- Submissions ----------
void mtl_sub_begin(void);
uint64_t mtl_sub_commit(void);                                     // returns the submission's fence
uint64_t mtl_last_fence(void);                                     // any thread
bool mtl_wait(uint64_t fence, uint64_t timeout_ns);                // any thread; false: timed out
void mtl_finish(void);                                             // the submissions so far have completed
void mtl_drain(void);                                              // ... and the presents
bool mtl_read_texels(const tex_t *t, unsigned level, unsigned layer, const NVNcopyRegion *r, uint8_t *dst, size_t row, size_t img);   // of what the GPU drew

// ---------- The replay's commands ----------
bool nvn_be_pass_open(void);
void nvn_be_pass_end(void);                                        // ends the open pass; none open: clears waiting in R get a pass of their own
void nvn_be_clear_rect(const p_clear_color *color, const p_clear_ds *ds);   // one of the two, of part of a target
void nvn_be_draw(const p_draw *arrays, const p_draw_idx *indexed); // one of the two
void nvn_be_dispatch(const p_dispatch *d);
void nvn_be_copy_b2b(uint64_t src, uint64_t dst, uint64_t n);
void nvn_be_update_ub(const void *data, uint64_t dst, uint64_t n);
void nvn_be_copy_b2t(const p_copy_b2t *c);
void nvn_be_copy_t2b(const p_copy_b2t *c);
void nvn_be_copy_t2t(const p_copy_t2t *c);
uint64_t nvn_be_sub_fence(void);                                   // the fence this submission will have
void nvn_be_signal_event(volatile uint32_t *val, uint32_t mode, uint32_t v);   // once the submission has completed
void nvn_be_report_counter(uint64_t addr);                         // ... a counter record {0, timestamp}

// ---------- Presents ----------
uint64_t mtl_present(const tex_t *t, double period_s, const int crop[4]);   // queued; returns its ticket (0: discarded)
void mtl_present_wait(uint64_t ticket);                            // until that present no longer reads its texture
double mtl_presented_time(uint64_t ticket);                        // seconds; 0: not yet, -1: never shown
bool mtl_link_active(void);                                        // a display link paces the presents
void mtl_link_set_interval(int refreshes);                         // a frame's time on screen, at 60 Hz
bool mtl_link_wait_tick(uint64_t timeout_ns);
void mtl_set_frame(uint64_t f);
double mtl_gpu_ms(uint64_t f);                                     // GPU time of a frame's submissions; -1 while one runs or when the frame is long gone

// ---------- The front ends (any thread) ----------
int mtl_fps_target(void);                                          // 30 | 60
void mtl_fps_set(int fps);
void mtl_upscale_set(int on);
void mtl_present_discard(int on);                                  // the app is in the background: nothing is shown
void dm_gfx_shot_at(long k, const char *path);                     // the k-th picture from now as a PNG
uint64_t mtl_gpu_allocated_mb(void);
