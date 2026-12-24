// When a frame is due, as vsync would have it. Pure functions; unit test tests/t_pace.c. Times in ns, 0: no period
#pragma once
#include <stdint.h>

typedef struct { uint64_t target; } nvn_pacer;   // when the last frame was due

// How long to wait now for the next frame's slot. Late by less than a period: none, the phase stays; by more: the cadence starts again from now
static inline uint64_t nvn_pace(nvn_pacer *p, uint64_t now, uint64_t period) {
    if (!period || !p->target) { p->target = now; return 0; }
    uint64_t next = p->target + period;
    if (now <= next) { p->target = next; return next - now; }
    p->target = now - next < period ? next : now;
    return 0;
}

// At a display link's tick: whether the frame on screen has had its period, so the next queued one is shown. Ticks wander by up to 2 ms
static inline int nvn_fifo_due(nvn_pacer *p, uint64_t now, uint64_t period) {
    if (period && p->target && now + 2000000 < p->target + period) return 0;
    p->target = now;
    return 1;
}

// The refreshes of a 60 Hz display a frame takes: the game's present interval, at least 2 when the player holds the game at 30 fps
static inline int nvn_hold_interval(int interval, int fps) { int least = fps == 30 ? 2 : 1; return interval > least ? interval : least; }

// The frame rate a phone can afford: the player's, held at 30 in Low Power Mode, and when hot (thermal state 2, serious, and up) unless the player turned
// that hold off. The system slows the phone down then anyway, and a game paced for 60 misses frames unevenly
static inline int nvn_fps_policy(int user_fps, int low_power, int thermal, int hold_hot) { return low_power || (hold_hot && thermal >= 2) ? 30 : user_fps; }
