// nn::swkbd: the console's software keyboard is the front end's text box. The SDK fills in the applet's arguments itself; only they are read here.
#include "hle_local.h"
#include "front.h"

typedef struct __attribute__((packed)) {   // nn::swkbd::ShowKeyboardArg, as far as it is read
    uint8_t _a[0x24];
    uint16_t title[65], subtitle[129], guide[257];
    uint8_t _b[2];
    int32_t max_units;
    uint8_t _c[0xd];
    bool wants_utf8;
    uint8_t _d[2];
    int32_t text_offset, text_units;       // what is in the box at first, in the work buffer
    uint8_t _e[0x108];
    const uint8_t *work;
} keyboard_arg;
_Static_assert(offsetof(keyboard_arg, subtitle) == 0xa6 && offsetof(keyboard_arg, guide) == 0x1a8 && offsetof(keyboard_arg, max_units) == 0x3ac &&
               offsetof(keyboard_arg, wants_utf8) == 0x3bd && offsetof(keyboard_arg, text_offset) == 0x3c0 && offsetof(keyboard_arg, work) == 0x4d0,
               "ShowKeyboardArg");
typedef struct { uint8_t *data; uint64_t capacity; } keyboard_text;
enum { RESULT_CANCELLED = 0x29F, MAX_UNITS = 1002, MAX_UTF8 = MAX_UNITS * 3 + 1, CLOCK_KEYBOARD = 2 };

static uint32_t utf16_next(const uint16_t **s, const uint16_t *end) {
    uint32_t c = *(*s)++;
    if (c >> 10 != 0xD800 >> 10 || *s == end || **s >> 10 != 0xDC00 >> 10) return c;
    return 0x10000 + ((c & 0x3FF) << 10) + (*(*s)++ & 0x3FF);
}
static size_t utf8_put(char *out, uint32_t c) {
    static const uint8_t lead[] = {0, 0xC0, 0xE0, 0xF0};
    size_t more = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    for (size_t i = more; i; i--, c >>= 6) out[i] = (char)(0x80 | (c & 0x3F));
    out[0] = (char)(lead[more] | c);
    return more + 1;
}
static void to_utf8(const uint16_t *s, size_t units, char *out, size_t capacity) {   // up to a 0
    const uint16_t *end = s + units;
    size_t n = 0;
    while (s < end && *s && n + 5 <= capacity) n += utf8_put(out + n, utf16_next(&s, end));
    out[n] = 0;
}
static size_t to_utf16(const char *s, uint16_t *out, size_t max_units) {
    size_t n = 0;
    while (*s && n < max_units) {
        uint32_t c = (uint8_t)*s++;
        int more = c < 0xC0 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        if (more) c &= 0x3Fu >> more;
        for (; more && *s; more--) c = c << 6 | (*s++ & 0x3F);
        if (c >= 0x10000 && n + 2 > max_units) break;   // no half of a pair
        if (c >= 0x10000) out[n++] = (uint16_t)(0xD7C0 + (c >> 10));
        out[n++] = (uint16_t)(c >= 0x10000 ? 0xDC00 | (c & 0x3FF) : c);
    }
    return n;
}

HLE_FORCE("_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE", "the front end's text box", Result, keyboard_show, keyboard_text *out,
          const keyboard_arg *arg) {
    char title[MAX_UTF8], subtitle[MAX_UTF8], guide[MAX_UTF8], text[MAX_UTF8] = "", typed[MAX_UTF8];
    uint16_t units[MAX_UNITS];
    size_t most = arg->max_units > 0 && arg->max_units < MAX_UNITS ? (size_t)arg->max_units : MAX_UNITS;
    to_utf8(arg->title, 65, title, sizeof title);
    to_utf8(arg->subtitle, 129, subtitle, sizeof subtitle);
    to_utf8(arg->guide, 257, guide, sizeof guide);
    if (arg->text_units > 0) to_utf8((const uint16_t *)(arg->work + arg->text_offset), (size_t)arg->text_units, text, sizeof text);
    guest_clock_freeze_for(CLOCK_KEYBOARD, 1);   // the game stands still meanwhile
    int ok = front_text_input(title, subtitle, guide, text, arg->max_units, typed, sizeof typed);
    guest_clock_freeze_for(CLOCK_KEYBOARD, 0);
    if (ok <= 0) return RESULT_CANCELLED;        // (or there is no window)
    if (!out->capacity) return RES_OK;
    size_t n = to_utf16(typed, units, most);
    memset(out->data, 0, out->capacity);
    if (arg->wants_utf8) to_utf8(units, n, (char *)out->data, out->capacity);
    else memcpy(out->data, units, n * 2 < out->capacity ? n * 2 : (out->capacity / 2 - 1) * 2);
    return RES_OK;
}
