// The game's vibration (nn::hid::VibrationValue: {amplitude low, frequency low, amplitude high, frequency high}) for Apple's haptics (front/gamepad.m).
#pragma once
#include <math.h>
#include <stdint.h>

// CoreHaptics plays weak values hardly at all, the Switch's actuators make 0.1 a firm landing: (a + sqrt(a)) / 2 (after atone/nxnative, MIT)
static inline float dm_haptic_gain(float a) { if (!(a > 0)) return 0; if (a > 1) a = 1; return (a + sqrtf(a)) * 0.5f; }
// CoreHaptics has one intensity and one sharpness for the two bands: the stronger band's amplitude, and the place of the frequencies, weighted by
// amplitude, between the ends of the Switch's range (40.875 and 1252.572 Hz, on a log scale)
static inline void dm_haptic_level(const float v[4], float *intensity, float *sharpness) {
    const float lo = log2f(40.875f), span = log2f(1252.572f) - lo;
    float low = fmaxf(v[0], 0), high = fmaxf(v[2], 0);
    float at_low = v[1] > 0 ? (log2f(v[1]) - lo) / span : 0.5f, at_high = v[3] > 0 ? (log2f(v[3]) - lo) / span : 0.5f;
    *intensity = dm_haptic_gain(fmaxf(low, high));
    *sharpness = low + high > 0 ? fminf(fmaxf((low * at_low + high * at_high) / (low + high), 0), 1) : 0.5f;
}

// The phone's own haptics are single pulses: at least 120 ms apart, at most 8 in a burst of 1.5 s, none for a value under 0.03 or older than 200 ms
typedef struct { float peak; uint64_t last_signal, burst_start, last_pulse; unsigned pulses; } dm_pulse_lim;
enum { DM_PULSE_GAP_NS = 120000000, DM_PULSE_STALE_NS = 200000000, DM_PULSE_BURST_NS = 1500000000, DM_PULSE_BURST_MAX = 8 };
static inline void dm_pulse_note(dm_pulse_lim *s, float peak, uint64_t now) {
    if (!(peak >= 0.03f)) return;
    if (!s->last_signal || now - s->last_signal > DM_PULSE_STALE_NS) { s->burst_start = now; s->pulses = 0; }
    s->last_signal = now; s->peak = fminf(fmaxf(peak, s->peak), 1);
}
static inline float dm_pulse_take(dm_pulse_lim *s, uint64_t now) {   // a pulse's strength, or 0
    if (now - s->last_signal > DM_PULSE_STALE_NS || now - s->burst_start > DM_PULSE_BURST_NS || s->pulses >= DM_PULSE_BURST_MAX) s->peak = 0;
    if (!(s->peak > 0) || (s->last_pulse && now - s->last_pulse < DM_PULSE_GAP_NS)) return 0;
    float p = s->peak; s->peak = 0; s->last_pulse = now; s->pulses++; return p;
}
