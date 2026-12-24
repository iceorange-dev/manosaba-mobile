// What the files of host/hle share among themselves
#pragma once
#include "config.h"
#include "hle.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

// HOLD(&lock): held to the end of the block
static inline pthread_mutex_t *mutex_hold(pthread_mutex_t *m) { pthread_mutex_lock(m); return m; }
static inline void mutex_release(pthread_mutex_t **m) { pthread_mutex_unlock(*m); }
#define HOLD(mutex) __attribute__((cleanup(mutex_release), unused)) pthread_mutex_t *held_ = mutex_hold(mutex)

// Results of the Horizon kernel (module 1)
enum {
    KR_INVALID_SIZE = 0xCA01, KR_INVALID_ADDRESS = 0xCC01, KR_OUT_OF_MEMORY = 0xD001, KR_INVALID_CURRENT_MEMORY = 0xD401, KR_INVALID_PERMISSION = 0xD801,
    KR_INVALID_REGION = 0xDC01, KR_INVALID_CORE = 0xE201, KR_INVALID_HANDLE = 0xE401, KR_INVALID_COMBINATION = 0xE801, KR_TIMED_OUT = 0xEA01,
    KR_CANCELLED = 0xEC01, KR_INVALID_ENUM = 0xF001, KR_BUSY = 0xF401, KR_INVALID_STATE = 0xFA01, KR_LIMIT_REACHED = 0x10801,
};

// Kernel calls. svc_dispatch: from the gate at guest address pc; a thread or synchronization call is hle_thread.c's (svc_thread: false when it is not one)
uint64_t svc_dispatch(int number, uint64_t *regs, uint64_t pc);
bool svc_thread(int number, uint64_t *regs);
void thr_svc_enter(uint64_t *regs, uint64_t pc);
void thr_svc_exit(void);
int dm_live_threads(void);

// A guest thread running a host function, made by the SDK itself so that its thread object is complete; called on a guest thread
void *dm_guest_thread_spawn(void (*fn)(void *), void *arg, int priority, size_t stack_size);
void dm_guest_thread_join(void *thread);

// Several names of the SDK answered by one function: static const hle_force_ent rows[] in the table of takeovers
#define TAKEOVERS(rows) DM_TABLE(swforce) static const hle_force_ent rows[]
#define ANSWER(mangled, function) {.name = mangled, .fn = (void *)(function), .why = "a constant answer"}

// ---------- Sound (hle_audio.c): PCM16 at 48 kHz, stereo or mono ----------
typedef struct { void *data; uint64_t capacity, size; } audio_buffer;   // the first 24 bytes of the game's AudioOutBuffer
typedef struct audio_output audio_output;
audio_output *audio_open(const void *key, void *event, int channels);   // key: the game's AudioOut; event: its SystemEvent, set with every buffer played
void audio_start(audio_output *o);
void audio_stop(audio_output *o);                                       // what is queued counts as played
void audio_close(audio_output *o);
bool audio_append(audio_output *o, audio_buffer *b);                    // false: the queue is full
audio_buffer *audio_played(audio_output *o);                            // the next one played, NULL: none
void audio_wait_played(audio_output *o, uint64_t ns);                   // until one is, at most ns (an output without an event)

// The system's side of an output (hle_audio_device.c): fill is called on a thread of its own whenever it wants bytes
typedef struct sound_device sound_device;
sound_device *sound_device_open(int channels, void (*fill)(void *context, void *out, uint32_t bytes), void *context);   // NULL: there is none
bool sound_device_start(sound_device *d, bool stalled);                 // stalled: it had stopped calling back. false: it refuses
void sound_device_stop(sound_device *d);
void sound_device_close(sound_device *d);

typedef struct { uint64_t buttons; int32_t lx, ly, rx, ry; } pad_state;
pad_state dm_script_pad(void);        // what DM_KEYS and the command channel hold now (hle_keys.c)

uint64_t answer_zero(void);
Result answer_failure(void);
enum { RES_PATH_NOT_FOUND = 0x202, RES_PATH_EXISTS = 0x402, RES_TARGET_NOT_FOUND = 0x7d402 };   // of nn::fs (module 2)

typedef struct { uint8_t bytes[0x80]; } __attribute__((aligned(16))) guest_event;   // room for an nn::os::SystemEvent the host hands to the game

void *sdk_symbol(const char *name);   // a function of the SDK the host calls itself; ends the program when it is missing
