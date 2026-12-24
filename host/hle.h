// The host's side of the console API: each function registers itself under the name the game's modules import.
// Switch code does not extend arguments narrower than 32 bits, which Apple's ABI expects of the caller: declare them int / unsigned and truncate.
// It passes variadic arguments in registers, Apple on the stack: "..." does not work here.
#pragma once
#include "dm.h"
#include "table.h"

typedef uint32_t Result;       // nn::Result
#define RES_OK 0u
#define RES_FAIL 0x2A2u        // what cut features (networking) answer

typedef struct { const char *name; void *fn; int direct; } hle_ent;   // direct: called on the guest's stack (hle_table.c)
#define HLE(mangled, ret, cname, ...)                                                             \
    static ret cname(__VA_ARGS__);                                                                \
    DM_TABLE(swhle) static const hle_ent hle_ent_##cname = {mangled, (void *)cname, 0}; \
    static ret cname(__VA_ARGS__)
// A takeover: the modules' references get the host's function although the SDK defines one. why: for the reader
typedef struct { const char *name; void *fn; } hle_force_ent;
#define HLE_FORCE(mangled, why, ret, cname, ...)                                                   \
    static ret cname(__VA_ARGS__);                                                                \
    DM_TABLE(swforce) static const hle_force_ent hle_force_##cname = {mangled, (void *)cname}; \
    static ret cname(__VA_ARGS__)
#define HLE_FORCE_OPT HLE_FORCE
uint64_t resolve_import(module_t *m, const char *name, int weak);     // what a reference no module defines gets
void gate_register(uint64_t ret_addr, const char *kind, int arg, uint64_t orig);

uint64_t dm_guest_frame(void);
int dm_fs_host_file(const char *path, char *out, size_t n);           // the host file behind a guest path; 0: none

// The front end's side of a console's state
int dm_opmode(void);                    // 0 handheld, 1 docked
void dm_set_opmode(int m);
void dm_focus_set(int st);              // 1 in focus, 2 out of focus, 3 background
int dm_focus_now(void);
void dm_audio_suspend(int on);
void dm_audio_reset(void);              // iOS restarted its media services: every audio unit is made again
uint64_t dm_audio_render_calls(void);

// `svc #n`, n = 0x80..0xff, put into the game by a rule of games/<id>/rules.py: fn gets x0..x30, may change them, returns 1
void dm_host_call_register(int num, int (*fn)(uint64_t *regs));
