// A test's checks: each prints a line; done() prints the count and gives main its result
#pragma once
#include <stdbool.h>
#include <stdio.h>
static int g_checks, g_failed;
static inline void check(bool ok) { g_checks++; g_failed += !ok; printf(ok ? "  ✓ " : "  ✗ "); }
#define CHECK(ok, ...) do { check(ok); printf(__VA_ARGS__); printf("\n"); } while (0)
static inline int done(void) { printf("%d checks, %d failed\n", g_checks, g_failed); return g_failed != 0; }
