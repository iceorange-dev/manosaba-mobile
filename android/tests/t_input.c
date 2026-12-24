// input_map.h
#include "input_map.h"
#include "check.h"

int main(void) {
    CHECK(input_key(AKEYCODE_BUTTON_A) == DM_BTN_A && input_key(AKEYCODE_BUTTON_R2) == DM_BTN_ZR && input_key(AKEYCODE_DPAD_LEFT) == DM_BTN_LEFT,
        "a controller's keys");
    CHECK(!input_key(AKEYCODE_VOLUME_UP) && !input_key(AKEYCODE_BUTTON_MODE), "volume and Home are not the game's");
    CHECK(input_stick(1) == DM_STICK_MAX && input_stick(-1.7f) == -DM_STICK_MAX && input_stick(.5f) == 16384, "a stick, its ends held");
    CHECK(input_axes(1, -1, .6f, .4f) == (DM_BTN_RIGHT | DM_BTN_UP | DM_BTN_ZL), "the hat and the triggers");
    input_rect r = input_picture(2800, 1264, 16.f / 9);
    CHECK(r.w == 2247 && r.h == 1264 && r.x == 276 && r.y == 0, "a 16:9 picture in a 2800x1264 window (%g x %g at %g, %g)", (double)r.w, (double)r.h,
        (double)r.x, (double)r.y);
    CHECK(input_picture(1924, 1080, 16.f / 9).w == 1924, "a window within 1%% of its shape is filled");
    float x = 276 + 2247 / 2.f, y = 632; CHECK(input_touch(r, &x, &y) && x > .499f && x < .501f && y == .5f, "the middle of the picture");
    x = 100; y = 632; CHECK(!input_touch(r, &x, &y) && x == 0, "a finger beside the picture is at its edge and not the game's");
    x = 276 + 2247; CHECK(!input_touch(r, &x, &y) && x < 1, "the right edge is outside, held below 1");
    return done();
}
