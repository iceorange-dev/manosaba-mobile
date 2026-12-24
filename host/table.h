// Tables the HLE macros fill, read back whole: a section of the executable, one entry a function.
#pragma once
#ifdef __APPLE__
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#define DM_TABLE(t) __attribute__((used, section("__DATA," #t)))
#define DM_TABLE_GET(t, n) ((const void *)getsectiondata(&_mh_execute_header, "__DATA", #t, (n)))
#else
#define DM_TABLE(t) __attribute__((used, retain, section(#t)))
#define DM_TABLE_GET(t, n) ({ extern const char __start_##t[] __attribute__((weak)), __stop_##t[] __attribute__((weak)); \
                              *(n) = (unsigned long)(__stop_##t - __start_##t); (const void *)__start_##t; })
#endif
