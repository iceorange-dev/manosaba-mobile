// link: host/runtime/plat_apple.c
// What the console tells an application, the clocks, the end of the program, the time zone and the fonts (hle/hle_oe.c, hle_os.c, hle_time.c, hle_pl.c).
#include "../hle/hle_oe.c"
#include "../hle/hle_os.c"
#include "../hle/hle_pl.c"
#include "../hle/hle_time.c"
#include <sys/wait.h>

static dm_config g_config = {.language = "zh-Hans"};
const dm_config *dm_cfg(void) { return &g_config; }
uint64_t answer_zero(void) { return 0; }
void crash_watch_frame(void) {}
static bool g_set;   // the notification event
static void clear_event(void *event) { (void)event; g_set = false; }
void *sdk_symbol(const char *name) { (void)name; return (void *)clear_event; }
void hle_bind_system_event(void *event, int autoclear) { (void)event; (void)autoclear; }
void hle_signal_system_event(void *event) { (void)event; g_set = true; }
static _Atomic int g_saving;
int dm_fs_save_pending(void) { return atomic_load(&g_saving); }
void dm_audio_suspend(int on) { (void)on; }
void dm_gfx_suspend(int on) { (void)on; }

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static void focus(void) {
    uint32_t message = 0;
    CHECK(oe_message_event() == &g_news_event && !g_set && !oe_pop_message(&message) && oe_focus() == FOCUS_IN);
    dm_focus_set(FOCUS_OUT);
    dm_focus_set(FOCUS_BACKGROUND);
    CHECK(g_set && oe_pop_message(&message) && message == MESSAGE_FOCUS_CHANGED && oe_focus() == FOCUS_BACKGROUND && !g_set && !oe_pop_message(&message));
    dm_focus_set(FOCUS_BACKGROUND);
    CHECK(!g_set);
    uint64_t code = oe_language();
    CHECK(!strcmp((char *)&code, "zh-Hans"));
}
static void freezing(void) {   // for two reasons at once: it goes on when both are over, from where it stood
    uint64_t before = guest_ns();
    guest_clock_freeze_for(1, 1);
    guest_clock_freeze_for(2, 1);
    uint64_t at = guest_ns();
    usleep(20000);
    guest_clock_freeze_for(1, 0);
    CHECK(guest_ns() == at && at - before < 10000000 && guest_clock_frozen_for(2) && !guest_clock_frozen_for(1));
    guest_clock_freeze_for(2, 0);
    CHECK(guest_ns() >= at && now_ns() - guest_ns() >= 20000000);
}
static void *finish_save(void *unused) { (void)unused; usleep(100000); atomic_store(&g_saving, 0); usleep(100000); oe_leave_section(); return NULL; }
static void shutdown_waits(void) {
    uint64_t start = now_ns();
    pid_t child = fork();
    if (!child) {
        pthread_t t;
        atomic_store(&g_saving, 1);
        oe_enter_section();
        pthread_create(&t, NULL, finish_save, NULL);
        dm_host_shutdown("a test");
    }
    int status;
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status) && now_ns() - start >= 200000000 && now_ns() - start < 3000000000);
}

static void set_zone(const char *name) { setenv("TZ", name, 1); tzset(); }
static void time_zones(void) {
    static const struct { const char *zone; time_t at; calendar_time local; int32_t offset; uint32_t week_day, year_day; } k[] = {
        {"Asia/Shanghai", 1792367400, {2026, 10, 19, 7, 50, 0, 0}, 28800, 1, 291}, {"Asia/Kathmandu", 1780281000, {2026, 6, 1, 8, 15, 0, 0}, 20700, 1, 151},
        {"America/New_York", 1767268800, {2026, 1, 1, 7, 0, 0, 0}, -18000, 4, 0}, {"America/New_York", 1782907200, {2026, 7, 1, 8, 0, 0, 0}, -14400, 3, 181},
    };
    calendar_time c;
    calendar_info info;
    int64_t out[2];
    int32_t n;
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        set_zone(k[i].zone);
        time_to_calendar(&c, &info, &k[i].at);
        CHECK(!memcmp(&c, &k[i].local, sizeof c) && info.offset == k[i].offset && info.week_day == k[i].week_day && info.year_day == k[i].year_day);
        CHECK(time_to_posix(&n, out, 2, &c) == RES_OK && n == 1 && out[0] == k[i].at);
    }
    const calendar_time twice = {2026, 11, 1, 1, 30, 0, 0}, skipped = {2026, 3, 8, 2, 30, 0, 0}, no_day = {2026, 2, 30, 12, 0, 0, 0};
    CHECK(time_to_posix(&n, out, 2, &twice) == RES_OK && n == 2 && out[0] == 1793511000 && out[1] == 1793514600);
    CHECK(time_to_posix(&n, out, 1, &twice) == RES_OK && n == 1 && out[0] == 1793511000);
    CHECK(time_to_posix(&n, out, 2, &skipped) == RES_OK && n == 0 && time_to_posix(&n, out, 2, &no_day) == RES_OK && n == 0);
}
static void clock_contexts(void) {   // the same one until the host's clock has moved against the guest's
    clock_context a, b;
    time_context(&a);
    time_context(&b);
    CHECK(!memcmp(&a, &b, sizeof a) && llabs(a.offset + a.made_at - time(NULL)) <= 1);
    atomic_fetch_add(&g_lag, 5000000000);
    time_context(&b);
    CHECK(b.offset - a.offset >= 4 && b.offset - a.offset <= 6);
}
static void fonts(void) {
    uint32_t plain[4] = {0x00010000, 0x11223344, 0x55667788, 0x99aabbcc}, a[6], b[6];
    a[0] = FONT_MAGIC ^ FONT_KEY;
    b[0] = FONT_MAGIC_SWAPPED ^ FONT_KEY_SWAPPED;
    for (int i = 0; i < 4; i++) { a[i + 2] = plain[i] ^ FONT_KEY; b[i + 2] = __builtin_bswap32(plain[i]) ^ FONT_KEY_SWAPPED; }
    CHECK(font_decrypt(a, sizeof a) == 16 && !memcmp(a, plain, 16) && font_decrypt(b, sizeof b) == 16 && !memcmp(b, plain, 16) && !font_decrypt(plain, 16));
}
int main(void) {
    focus();
    freezing();
    shutdown_waits();
    time_zones();
    clock_contexts();
    fonts();
    printf("t_system: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
