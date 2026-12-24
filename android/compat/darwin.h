// Included into every host source of the Android build (-include): what the shared sources call by Darwin's name and Linux has under another. What
// differs in behaviour goes through host/plat.h instead.
#pragma once
#ifndef __ASSEMBLER__   // (the .S files get it too)
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC       // neither counts sleep
static inline uint64_t clock_gettime_nsec_np(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec; }
#define st_mtimespec st_mtim
// Darwin names the calling thread only; Linux refuses more than 15 characters
static inline int dm_setname_self(const char *name) { char n[16]; snprintf(n, sizeof n, "%s", name); return pthread_setname_np(pthread_self(), n); }
#define pthread_setname_np(name) dm_setname_self(name)
#endif
