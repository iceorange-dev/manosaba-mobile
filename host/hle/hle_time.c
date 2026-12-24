// nn::time: the console's clocks and time zone are the host's. PosixTime is seconds in 64 bits; time_t, struct timespec and struct tm are the same on both.
#include "hle_local.h"
#include <time.h>

typedef struct { int16_t year; int8_t month, day, hour, minute, second, _pad; } calendar_time;
typedef struct { uint32_t week_day, year_day; char zone[8]; uint32_t summer; int32_t offset; } calendar_info;
typedef struct { int64_t offset, made_at; uint8_t clock[16]; } clock_context;   // the user's time = offset + the steady clock (the one there is: id 0)
_Static_assert(sizeof(calendar_time) == 8 && sizeof(calendar_info) == 0x18 && sizeof(clock_context) == 0x20, "nn::time");

static Result user_seconds(int64_t *out) { *out = time(NULL); return RES_OK; }
static int user_timespec(struct timespec *out) { return clock_gettime(CLOCK_REALTIME, out); }
TAKEOVERS(k_clocks) = {
    ANSWER("_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", user_seconds),
    ANSWER("_ZN2nn4time26StandardNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", user_seconds),
    ANSWER("_ZN2nn4time41GetStandardUserSystemClockCurrentTimespecEP8timespec", user_timespec),      // what clock_gettime(CLOCK_REALTIME) reads
    ANSWER("_ZN2nn4time43GetAdjustableUserSystemClockCurrentTimespecEP8timespec", user_timespec),
    ANSWER("localtime", localtime),   // the SDK's own have no time zone
    ANSWER("localtime_r", localtime_r),
    // Clock snapshots: nothing the game imports makes one
    ANSWER("_ZN2nn4time20CalculateSpanBetweenEPNS_8TimeSpanERKNS0_13ClockSnapshotES5_", answer_zero),
    ANSWER("_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_", answer_zero),
};
HLE_FORCE("_ZN2nn4time37GetStandardSteadyClockCurrentTimespecEP8timespec", "CLOCK_MONOTONIC: the guest clock", int, time_steady, struct timespec *out) {
    uint64_t ns = guest_ns();
    *out = (struct timespec){(time_t)(ns / 1000000000), (long)(ns % 1000000000)};
    return 0;
}

// Unity's clock starts only once it has a context, reads the time once and goes on with the system counter; a new context makes it read again. So it gets
// a new one only when the host's clock has moved against the guest's: after the background or the keyboard, or when somebody set it
HLE_FORCE("_ZN2nn4time23StandardUserSystemClock21GetSystemClockContextEPNS0_18SystemClockContextE", "the user's clock over the steady one", Result,
          time_context, clock_context *out) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static clock_context now;
    int64_t steady = (int64_t)(guest_ns() / 1000000000), offset = time(NULL) - steady;
    HOLD(&lock);
    if (llabs(offset - now.offset) > 2) now = (clock_context){.offset = offset, .made_at = steady};
    *out = now;
    return RES_OK;
}

static calendar_time calendar_of(const struct tm *t) {
    return (calendar_time){.year = (int16_t)(t->tm_year + 1900), .month = (int8_t)(t->tm_mon + 1), .day = (int8_t)t->tm_mday, .hour = (int8_t)t->tm_hour,
                           .minute = (int8_t)t->tm_min, .second = (int8_t)t->tm_sec};
}
HLE_FORCE("_ZN2nn4time14ToCalendarTimeEPNS0_12CalendarTimeEPNS0_22CalendarAdditionalInfoERKNS0_9PosixTimeE", "in the host's time zone", Result,
          time_to_calendar, calendar_time *out, calendar_info *info, const time_t *seconds) {
    struct tm t;
    localtime_r(seconds, &t);
    if (out) *out = calendar_of(&t);
    if (!info) return RES_OK;
    *info = (calendar_info){(uint32_t)t.tm_wday, (uint32_t)t.tm_yday, {0}, t.tm_isdst > 0, (int32_t)t.tm_gmtoff};
    strlcpy(info->zone, t.tm_zone, sizeof info->zone);
    return RES_OK;
}
// None for a local time that does not exist, two when the clocks went back over it, in order. Each is checked by converting it back
HLE_FORCE("_ZN2nn4time11ToPosixTimeEPiPNS0_9PosixTimeEiRKNS0_12CalendarTimeE", "in the host's time zone", Result, time_to_posix, int32_t *count, int64_t *out,
          int32_t max, const calendar_time *local) {
    calendar_time wanted = *local;
    wanted._pad = 0;
    int64_t found[2];
    int n = 0;
    for (int summer = 0; summer <= 1; summer++) {
        struct tm t = {.tm_year = local->year - 1900, .tm_mon = local->month - 1, .tm_mday = local->day, .tm_hour = local->hour, .tm_min = local->minute,
                       .tm_sec = local->second, .tm_isdst = summer};
        time_t seconds = mktime(&t);
        if (seconds == -1 || !localtime_r(&seconds, &t)) continue;
        calendar_time back = calendar_of(&t);
        if (!memcmp(&back, &wanted, sizeof back) && !(n && found[0] == seconds)) found[n++] = seconds;
    }
    if (n == 2 && found[0] > found[1]) {
        int64_t later = found[0];
        found[0] = found[1];
        found[1] = later;
    }
    *count = n < max ? n : max;
    memcpy(out, found, (size_t)*count * sizeof *out);
    return RES_OK;
}
