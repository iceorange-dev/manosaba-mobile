// "[2026-10-20T03:04:05.678Z] " before every line of stderr, however it arrives (LOG writes a line in two calls). The crash report's first part goes
// around it with write(2).
#pragma once
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static inline int logstamp_write(void *fd, const char *p, int len) {
    static int inside_line; const char *end = p + len; int out = (int)(intptr_t)fd;
    while (p < end) {
        if (!inside_line) {
            struct timespec ts; struct tm u; char day[24], b[40];
            clock_gettime(CLOCK_REALTIME, &ts); gmtime_r(&ts.tv_sec, &u); strftime(day, sizeof day, "%Y-%m-%dT%H:%M:%S", &u);
            if (write(out, b, (size_t)snprintf(b, sizeof b, "[%s.%03ldZ] ", day, ts.tv_nsec / 1000000)) < 0) return -1;
        }
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        ssize_t w = write(out, p, (size_t)((nl ? nl + 1 : end) - p)); if (w < 0) return -1;
        p += w; inside_line = p[-1] != '\n';
    }
    return len;
}
static inline FILE *logstamp_stream(int fd) {
    FILE *f = funopen((void *)(intptr_t)fd, NULL, logstamp_write, NULL, NULL);
    if (f) setvbuf(f, NULL, _IOLBF, 0);
    return f;
}
static inline void logstamp_stderr(void) { fflush(stderr); FILE *f = logstamp_stream(fileno(stderr)); if (f) stderr = f; }
