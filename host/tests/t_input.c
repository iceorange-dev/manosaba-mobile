// The sticks as buttons (dm_input.h) and the game's vibration as Apple's haptics play it (haptics_map.h).
#include "../dm_input.h"
#include "../haptics_map.h"
#include <stdbool.h>
#include "check.h"
static bool near(float a, float b) { return fabsf(a - b) < 1e-3f; }
int main(void) {
    CHECK(!dm_stick_dirs(16383, -16383, 0, 0) && dm_stick_dirs(-16384, 16384, 0, 0) == (DM_BTN_STICK_L_LEFT | DM_BTN_STICK_L_UP),
        "half the range counts");
    CHECK(dm_stick_dirs(32767, 0, 0, -32767) == (DM_BTN_STICK_L_RIGHT | DM_BTN_STICK_R_DOWN), "each stick its own");

    float i, s; dm_haptic_level((float[4]){0.2f, 40.875f, 0.6f, 1252.572f}, &i, &s);
    CHECK(near(dm_haptic_gain(0.1f), 0.208f) && dm_haptic_gain(1) == 1 && !dm_haptic_gain(-1) && !dm_haptic_gain(NAN), "gain");
    CHECK(near(i, dm_haptic_gain(0.6f)) && near(s, 0.75f), "two bands: intensity %.2f, sharpness %.2f", i, s);
    dm_haptic_level((float[4]){0, 160, 0, 320}, &i, &s); CHECK(i == 0 && s == 0.5f, "silence");

    const uint64_t ms = 1000000, t = 1000 * ms; dm_pulse_lim a = {0}, b = {0}, c = {0}; int pulses = 0;
    dm_pulse_note(&a, 0.02f, t); CHECK(!dm_pulse_take(&a, t), "too weak");
    dm_pulse_note(&a, 0.3f, t); CHECK(near(dm_pulse_take(&a, t), 0.3f), "at once");
    dm_pulse_note(&a, 0.5f, t + 50 * ms);
    CHECK(!dm_pulse_take(&a, t + 50 * ms) && near(dm_pulse_take(&a, t + 130 * ms), 0.5f), "the next one 120 ms later, at the strongest");
    for (uint64_t k = 0; k < 14; k++) { dm_pulse_note(&b, 0.4f, t + k * 100 * ms); pulses += dm_pulse_take(&b, t + k * 100 * ms + 30 * ms) > 0; }
    CHECK(pulses >= 6 && pulses <= 8, "%d pulses in a burst", pulses);
    dm_pulse_note(&c, 0.4f, t); CHECK(!dm_pulse_take(&c, t + 250 * ms), "too old");
    return checked();
}
