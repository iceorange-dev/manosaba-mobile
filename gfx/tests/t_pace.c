// Pacer unit tests: given a clock sequence, the expected wait durations are hand-calculated. The period 16.666 ms is written as P = 16666667 ns.
#include "../nvn/nvn_pace.h"
#include <stdio.h>

// Frames shown at a display link. A 60 Hz link from t = 1 s whose tick timestamps
// wander up to 0.2 ms either way; a game presenting at its period, 2 ms before the tick, but every 10th frame 0.7 period late, so the next one is
// queued behind it by the following tick; at most 3 frames queued (the game waits at its acquire, then presents right after the tick that freed
// one); ticks [off_a, off_b) never come (a silent link); 600 ticks
typedef struct { int produced, shown, in_order, min_gap, held; } fifo_sim;   // held: ticks a frame was queued and its period over, not shown
static fifo_sim fifo_run(int itv, int off_a, int off_b) {
    const uint64_t P = 16666667, period = (uint64_t)itv * P, T0 = 1000000000ull;
    int qid[4], qn = 0, next = 0, last_k = -1, last_id = -1; uint64_t ready_after = 0; nvn_pacer pc = {0};
    fifo_sim s = {0, 0, 1, 1 << 30, 0};
    for (int k = 0; k < 600; k++) {
        uint64_t T = T0 + (uint64_t)k * P + (uint64_t)(((int64_t)((k * 7919) % 41) - 20) * 10000);
        for (;;) {   // frames ready by this tick join the queue while it has room
            uint64_t r = T0 + (uint64_t)next * period - 2000000 + (next % 10 == 9 ? period * 7 / 10 : 0);
            if (r < ready_after) r = ready_after;
            if (r > T || qn >= 3) break;
            qid[qn++] = next++; s.produced++;
        }
        if (k >= off_a && k < off_b) continue;
        if (!qn) continue;
        if (!nvn_fifo_due(&pc, T, period)) { s.held += last_k >= 0 && k - last_k >= itv; continue; }
        if (last_k >= 0) { int gap = k - last_k; if (gap < s.min_gap) s.min_gap = gap; }
        s.in_order &= qid[0] > last_id; last_id = qid[0]; last_k = k; s.shown++;
        int full = qn >= 3;
        for (int i = 1; i < qn; i++) qid[i - 1] = qid[i];
        qn--;
        if (full) ready_after = T + 1;   // the game waited for room: its next frame comes right after this tick
    }
    return s;
}

int main(void) {
    const uint64_t P = 16666667, MS = 1000000;
    struct { uint64_t now, period, want; const char *why; } c[] = {
        {1000 * MS, P, 0, "first frame: start the cadence, no wait"},
        {1005 * MS, P, 1000 * MS + P - 1005 * MS, "5 ms early: wait until 1000+P"},
        {1000 * MS + 2 * P - 2 * MS, P, 2 * MS, "third frame 2 ms early: wait 2 ms"},
        {1000 * MS + 3 * P + 3 * MS, P, 0, "3 ms late (less than one period): present immediately, present slot stays 1000+3P"},
        {1000 * MS + 4 * P - 1 * MS, P, 1 * MS, "next frame 1 ms early: wait until 1000+4P on the original phase"},
        {1000 * MS + 7 * P, P, 0, "two periods behind (stutter): restart the cadence from now, no burst of catch-up presents"},
        {1000 * MS + 7 * P + 4 * MS, P, P - 4 * MS, "next frame after the restart: wait until the new target"},
        {1000 * MS + 9 * P, 0, 0, "period 0 (DM_PRESENT_HZ=0): no wait"},
        {1000 * MS + 9 * P + 1 * MS, 2 * P, 2 * P - 1 * MS, "switch back to interval 2: present slot = previous frame time 9P + 2P"},
        {1000 * MS + 11 * P + 3 * MS, 2 * P, 2 * P - 3 * MS, "interval 2, next frame: present slot 13P"},
    };
    nvn_pacer p = {0}; int fail = 0, n = sizeof c / sizeof *c;
    for (int i = 0; i < n; i++) {
        uint64_t got = nvn_pace(&p, c[i].now, c[i].period);
        int ok = got == c[i].want;
        printf("%-52s expected wait %8.3f ms → got %8.3f ms %s\n", c[i].why, c[i].want / 1e6, got / 1e6, ok ? "✓" : "✗");
        fail += !ok;
    }
    #define CHECK(what, ok) do { int ok_ = (ok); n++; fail += !ok_; printf("%-52s %s\n", what, ok_ ? "✓" : "✗"); } while (0)
    for (int itv = 1; itv <= 2; itv++) {
        fifo_sim s = fifo_run(itv, -1, -1), quiet = fifo_run(itv, 200, 260);
        CHECK("every frame shown, in order, for its interval", s.in_order && s.produced - s.shown <= 3 && s.min_gap == itv && !s.held);
        CHECK("... also when the link falls silent for a second", quiet.in_order && quiet.produced - quiet.shown <= 3 && quiet.min_gap == itv && !quiet.held);
    }
    CHECK("a frame takes the game's interval, at least 2 at 30 fps", nvn_hold_interval(1, 60) == 1 && nvn_hold_interval(1, 30) == 2 && nvn_hold_interval(3, 30) == 3 && nvn_hold_interval(0, 60) == 1);
    CHECK("30 fps in Low Power Mode or hot, unless that hold is off", nvn_fps_policy(60, 0, 1, 1) == 60 && nvn_fps_policy(60, 1, 0, 1) == 30 && nvn_fps_policy(60, 0, 2, 1) == 30 && nvn_fps_policy(60, 0, 3, 0) == 60 && nvn_fps_policy(30, 0, 0, 1) == 30);
    printf("%d checks, %d failed\n", n, fail); return fail ? 1 : 0;
}
