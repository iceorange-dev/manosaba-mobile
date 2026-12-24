// The software keyboard (hle/hle_swkbd.c): the applet's arguments laid out by hand, the front end's answer written back as the SDK's String.
#include "../hle/hle_swkbd.c"

static const char *g_typed;   // NULL: cancelled
static char g_title[64], g_text[64];
static int g_frozen;
void guest_clock_freeze_for(int reason, int on) { g_frozen += on ? reason : -reason; }
int front_text_input(const char *title, const char *subtitle, const char *guide, const char *text, int max, char *out, int capacity) {
    (void)subtitle; (void)guide; (void)max;
    strlcpy(g_title, title, sizeof g_title);
    strlcpy(g_text, text, sizeof g_text);
    if (g_typed && g_frozen) strlcpy(out, g_typed, (size_t)capacity);
    return g_typed != NULL;
}
static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static uint8_t g_out[0x7d4];
static Result show(const char *typed, bool utf8, int max) {
    static uint16_t work[] = {0, 0, 'H', 0xD83D, 0xDE00, 0};   // "H" and U+1F600, 4 bytes in
    keyboard_arg arg = {.title = {0x8D77, 0x540D}, .max_units = max, .wants_utf8 = utf8, .text_offset = 4, .text_units = 3, .work = (uint8_t *)work};
    keyboard_text out = {g_out, sizeof g_out};
    memset(g_out, 0xAA, sizeof g_out);
    g_typed = typed;
    return keyboard_show(&out, &arg);
}
static bool wrote(const void *bytes, size_t n) {   // and zeros after them
    for (size_t i = n; i < sizeof g_out; i++) if (g_out[i]) return false;
    return !memcmp(g_out, bytes, n);
}
int main(void) {
    CHECK(show("\u00dcn\u540d", true, 16) == RES_OK && wrote("\u00dcn\u540d", 6) && !g_frozen);
    CHECK(!strcmp(g_title, "\u8d77\u540d") && !strcmp(g_text, "H\U0001F600"));
    CHECK(show(NULL, true, 16) == RESULT_CANCELLED && g_out[0] == 0xAA);
    CHECK(show("A\u540d", false, 16) == RES_OK && wrote((uint16_t[]){'A', 0x540D}, 4));
    CHECK(show("ABCDE", true, 3) == RES_OK && wrote("ABC", 3));
    CHECK(show("a\U0001F600", true, 2) == RES_OK && wrote("a", 1));     // no half of a pair
    CHECK(show("a\U0001F600", false, 0) == RES_OK && wrote((uint16_t[]){'a', 0xD83D, 0xDE00}, 6));
    printf("t_swkbd: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
