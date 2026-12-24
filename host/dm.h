// What every part of the host shares: logging, the loaded modules, the clocks, the frame count, and the calls between its parts.
#pragma once
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "slots.h"

#define MAX_MOD 8
#define LOG(...) do { fprintf(stderr, "[dm] " __VA_ARGS__); fputc('\n', stderr); } while (0)
#define die(...) do { LOG("FATAL " __VA_ARGS__); abort(); } while (0)

typedef struct {
    char name[16];
    uint8_t *base; size_t size;                                    // the image in this process, its patch area included
    uint64_t text_end, ro_off, data_off, patch_off, key_page_off;  // the product's fixups table (tools/patch_nso.py)
    uint64_t key_idx[4];                                           // where the key page holds each of the four slots below
    const struct elf_dyn *dyn; const struct elf_sym *symtab; const char *strtab; unsigned nsym;
    uint32_t *symh, symh_mask;                                     // name -> symbol index, open addressing; the first definition of a name wins
    uint64_t init;                                                 // DT_INIT: registers the module and runs its init_array
} module_t;
extern module_t g_mod[MAX_MOD];
extern int g_nmod;
// The thread slots the rewritten guest code reads: the Switch's x18, tpidr_el0, tpidrro_el0 (the ThreadLocalRegion), and the host's gate
extern dm_slot g_key18, g_keytls, g_keytlr, g_keygate;

void load_modules(const char *dir, const char *names);             // names separated by spaces
void run_module_inits(void);
void *module_sym(module_t *m, const char *name);
void *guest_sym(const char *name);
module_t *module_of(const void *p);

// Gates: the rewriter's svc and timer sites arrive here; ret_addr names the site, regs are x0..x30 and may be changed
uint64_t gate_dispatch(uint64_t ret_addr, uint64_t *regs);
enum { OBS_MAX = 32 };
void gate_obs_set(int id, void (*fn)(const uint64_t *regs));       // fn runs at the observation site id of games/<id>/rules.py

extern uint64_t g_t0_ns;                                           // when the host started
uint64_t now_ns(void);
uint64_t guest_ns(void);                                           // stands still while frozen
int dm_detclock_enabled(void);
void dm_guest_clock_advanced(void);
void guest_clock_freeze(int on);
void guest_clock_freeze_for(int reason, int on);                   // reason: 1 background, 2 the system keyboard
int guest_clock_frozen_for(int reason);
void dm_guest_frame_tick(void);                                    // every present
uint64_t dm_nvn_frame_count(void);

// Host functions run on a host stack of the calling guest thread (hstack.S): guest stacks can be 4 KiB. dm_hwrap(fn) is what the guest gets in
// place of fn. DM_HREC: the record a call leaves at that stack's top; dm_hstack_record finds it for a stopped thread
#define DM_HREC 192
void *dm_hwrap(void *fn);
void *const *dm_hwrap_vt(void *const *vt, int n);
const uint64_t *dm_hstack_record(uint64_t tsd, uint64_t top);
// The guest's return address, in a host function it called and in unimpl_c (entry.S): past the stack switch, whose frame record holds it
extern char dm_hcall_ret[];
#define DM_GUEST_RA() ((uint64_t)__builtin_return_address(0) == (uint64_t)dm_hcall_ret \
                       ? ((const uint64_t *)*(const uint64_t *)__builtin_frame_address(0))[1] : (uint64_t)__builtin_return_address(0))
#define DM_UNIMPL_GUEST_RA() ({ const uint64_t *b_ = (const uint64_t *)*(const uint64_t *)__builtin_frame_address(0); \
                                b_[1] == (uint64_t)dm_hcall_ret ? ((const uint64_t *)b_[0])[1] : b_[1]; })
// Frame pointers go up the stack, but for the one step from the host stack to the guest's
static inline int dm_fp_step_ok(uint64_t fp, uint64_t nfp, int *jumps) { return nfp > fp || (nfp && !(*jumps)++); }
void dm_backtrace(uint64_t fp);

// crash.c
void crash_install(void);
void crash_thread_init(void);                                      // each guest thread's own signal stack
void crash_set_dump_hook(void (*fn)(void));                        // what the report adds: every guest thread's state
void crash_set_wait_dump(void (*fn)(void));                        // and, when a run is stuck, what the graphics side waits for
void crash_watch_start(unsigned seconds);                          // ends the process after so long, or 15 s without a frame
void crash_watch_frame(void);
void dm_fault_hook_register(int (*fn)(void *addr, int is_write, void *uc));   // 1: handled, run the instruction again
void dm_guest_write_prep_register(void (*fn)(void *addr, size_t len));
// before a system call writes guest memory: write protection would fail it with EFAULT
void dm_guest_write_prepare(void *addr, size_t len);
void dm_guest_unmap_register(void (*fn)(void *addr, size_t len));  // before the host gives guest memory back

void *objmap_get(const void *guest);                               // guest object -> host object
void objmap_put(const void *guest, void *host);
void *objmap_del(const void *guest);
void hle_signal_system_event(void *g);                             // any thread
void hle_bind_system_event(void *g, int autoclear);                // a guest thread

void dm_gfx_suspend(int on);                                       // 1: returns once the GPU is idle, then presents wait; 0: goes on
void dm_gfx_shot_at(long k, const char *path);                     // the k-th frame from now as a PNG
void dm_host_shutdown(const char *why);                            // the orderly exit
void hid_keys_init(void);
void dm_cmd_start(void);
void dm_term_install(void);
void svc_thread_dump(void);
uint32_t svc_thread_main_init(void);
void guest_thread_init(void);
void dm_yield_top(char *out, size_t n);

// Diagnostics that are gone; host/hle and gfx still name them (diag/diag.c)
extern struct dm_flags { int thr, svc, fs, movie, dbg, imports, bootprof; } g_flag;
enum { PROF_FS_READ, PROF_WAIT_LOCK, PROF_WAIT_CV, PROF_WAIT_ADDR, PROF_WAIT_SYNC, PROF_SLEEP, PROF_MAIN_WAIT, PROF_GFX_PRESENT, PROF_GFX_SHADER };
void dm_prof_add(int id, uint64_t ns, uint64_t bytes);
void dm_shot_written(const char *path, int ok);
