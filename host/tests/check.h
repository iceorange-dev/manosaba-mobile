#pragma once
#include <stdio.h>
static int g_checks, g_failed;
#define CHECK(ok, ...) do { g_checks++; if (!(ok)) { g_failed++; printf("✗ %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static inline int checked(void) { printf("%d checks, %d failed\n", g_checks, g_failed); return g_failed != 0; }
