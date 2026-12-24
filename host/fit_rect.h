// Where the game's picture goes in the window, in whole points: centred at its aspect ratio, or, when a region the system reserves for a camera
// overlaps it there, the largest place clear of every region that is nearest the centre (the iPhone Duo's outer display has its camera over the corner
// of a centred 16:9 picture).
#pragma once
#include <math.h>
#include <stdbool.h>
#include <string.h>

typedef struct { double x, y, w, h; } dm_rect;

static inline bool dm_rect_overlap(dm_rect a, dm_rect b) {
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
// The largest rectangle of the ratio (width / height) centred in b; a difference under 1% fills b
static inline dm_rect dm_fit_center(dm_rect b, double ratio) {
    if (b.w <= 0 || b.h <= 0 || fabs(b.w / b.h / ratio - 1) < 0.01) return b;
    double w = fmin(b.w, floor(b.h * ratio)), h = fmin(b.h, floor(b.w / ratio));
    return (dm_rect){b.x + floor((b.w - w) / 2), b.y + floor((b.h - h) / 2), w, h};
}

enum { DM_FIT_MAX_AVOID = 4 };
// Each region leaves the picture one of four sides: every choice of sides gives an area, and the best picture of all of them is taken
static inline dm_rect dm_fit_rect(dm_rect b, double ratio, const dm_rect *avoid, int n) {
    const dm_rect c = dm_fit_center(b, ratio); dm_rect best = c; double best_area = 0, best_far = 0; bool hit = false;
    if (n > DM_FIT_MAX_AVOID) n = DM_FIT_MAX_AVOID;
    for (int i = 0; i < n; i++) hit |= dm_rect_overlap(avoid[i], c);
    if (!hit) return c;
    for (int sides = 0; sides < 1 << 2 * n; sides++) {
        double x0 = b.x, y0 = b.y, x1 = b.x + b.w, y1 = b.y + b.h;
        for (int i = 0; i < n; i++) {
            if (!dm_rect_overlap(avoid[i], b)) continue;
            switch (sides >> 2 * i & 3) {
            case 0: y1 = fmin(y1, floor(avoid[i].y)); break;                 // above it
            case 1: y0 = fmax(y0, ceil(avoid[i].y + avoid[i].h)); break;     // below
            case 2: x1 = fmin(x1, floor(avoid[i].x)); break;                 // on its left
            case 3: x0 = fmax(x0, ceil(avoid[i].x + avoid[i].w)); break;
            }
        }
        double w = fmin(x1 - x0, floor((y1 - y0) * ratio)), h = floor(w / ratio);
        if (x1 <= x0 || y1 <= y0 || w <= 0 || h <= 0) continue;
        double x = fmin(fmax(round(c.x + c.w / 2 - w / 2), x0), x1 - w), y = fmin(fmax(round(c.y + c.h / 2 - h / 2), y0), y1 - h);
        double far = hypot(x + w / 2 - c.x - c.w / 2, y + h / 2 - c.y - c.h / 2);
        if (w * h > best_area || (w * h == best_area && far < best_far)) { best_area = w * h; best_far = far; best = (dm_rect){x, y, w, h}; }
    }
    return best;
}

// The camera cutout of the iPhone Duo's outer display (iPhone19,4, 1398x2034 pixels), which iOS 27.1 does not report on the device: 84x82 points at the
// corner the side inset of the w x h points view names
static inline bool dm_known_cutout(const char *machine, unsigned sw, unsigned sh, double w, double h, double left, double right, dm_rect *out) {
    if (strcmp(machine, "iPhone19,4") || fmin(sw, sh) != 1398 || (left > 0) == (right > 0)) return false;
    *out = left > 0 ? (dm_rect){0, 0, 84, 82} : (dm_rect){w - 84, h - 82, 84, 82};
    return true;
}
