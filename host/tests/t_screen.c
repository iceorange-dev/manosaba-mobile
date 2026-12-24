// Where the picture goes (fit_rect.h) and how large it is rendered (native_size.h).
#include "../fit_rect.h"
#include "../native_size.h"
#include "check.h"
static const double R = 16.0 / 9;
static bool is(dm_rect r, double x, double y, double w, double h) { return r.x == x && r.y == y && r.w == w && r.h == h; }
int main(void) {
    const dm_rect duo = {0, 0, 678, 466}; dm_rect cut;   // the iPhone Duo's outer display
    CHECK(is(dm_fit_rect(duo, R, NULL, 0), 0, 42, 678, 381), "centred, bars above and below");
    CHECK(is(dm_fit_rect((dm_rect){0, 0, 932, 430}, R, &(dm_rect){20, 150, 40, 130}, 1), 84, 0, 764, 430),
        "bars at the sides, the island in one of them");
    CHECK(is(dm_fit_rect((dm_rect){0, 0, 1290, 720}, R, NULL, 0), 0, 0, 1290, 720), "within 1%%: the whole view");
    CHECK(is(dm_fit_rect(duo, R, &(dm_rect){31.5, 36.5, 33, 33}, 1), 0, 70, 678, 381), "a camera over the top-left corner: down, at the same size");
    CHECK(is(dm_fit_rect(duo, R, &(dm_rect){613, 396, 34, 34}, 1), 0, 15, 678, 381), "over the bottom-right one: up");
    CHECK(is(dm_fit_rect(duo, R, (dm_rect[]){{31, 36, 34, 34}, {613, 396, 34, 34}}, 2), 65, 52, 613, 344), "over both: smaller, between them");
    CHECK(is(dm_fit_rect((dm_rect){0, 0, 640, 360}, R, &(dm_rect){10, 10, 30, 30}, 1), 40, 12, 600, 337), "no bars to move into: smaller");
    CHECK(is(dm_fit_rect(duo, R, &(dm_rect){-10, -10, 700, 500}, 1), 0, 42, 678, 381), "a region over everything: centred");
    CHECK(dm_known_cutout("iPhone19,4", 1398, 2034, 678, 466, 84, 0, &cut) && is(dm_fit_rect(duo, R, &cut, 1), 0, 82, 678, 381),
        "the Duo's cutout on the left");
    CHECK(dm_known_cutout("iPhone19,4", 1398, 2034, 678, 466, 0, 84, &cut) && is(dm_fit_rect(duo, R, &cut, 1), 0, 3, 678, 381),
        "on the right, turned round");
    CHECK(!dm_known_cutout("iPhone19,4", 2007, 2853, 951, 669, 84, 0, &cut) && !dm_known_cutout("iPhone18,4", 1398, 2034, 678, 466, 84, 0, &cut),
        "none on its inner display or another phone");

    static const struct { unsigned w, h, dw, dh, W, H; } sizes[] = {   // dw x dh 0: any
        {2608, 1200, 0, 0, 2132, 1200}, {1200, 2608, 0, 0, 2132, 1200}, {2736, 1260, 0, 0, 2240, 1260}, {1920, 1080, 0, 0, 1920, 1080},
            {2732, 2048, 0, 0, 2730, 1536}, {600, 300, 0, 0, 0, 0},
        {1398, 2034, 2852, 1604, 2034, 1144}, {2007, 2853, 2852, 1604, 2852, 1604}, {2007, 2853, 2034, 1144, 2034, 1144},
            {2007, 2853, 2000, 1604, 1998, 1124}, {600, 300, 2852, 1604, 0, 0}};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        unsigned W = 0, H = 0;
        int ok = sizes[i].dw ? dm_native_fit(sizes[i].w, sizes[i].h, sizes[i].dw, sizes[i].dh, &W, &H)
            : dm_native_size(sizes[i].w, sizes[i].h, &W, &H);
        CHECK(ok == (sizes[i].W != 0) && (!ok || (W == sizes[i].W && H == sizes[i].H)), "a screen of %ux%u within %ux%u: %ux%u", sizes[i].w,
            sizes[i].h, sizes[i].dw, sizes[i].dh, W, H);
    }
    return checked();
}
