// The host's own gate (_dm_gate in host/runtime/entry.S) called for every row of gates.tsv: gate_test <gates.tsv>...   exit code 0: all hold
// Every register holds its own pattern; the stand-in for the host's C code writes what that kind of call answers (svc x0 to x7, a timer its register,
// an observed function nothing) and spoils everything C may spoil. Then those answers and nothing else must have changed, the flags included.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gate_call(const uint64_t in[30], uint64_t out[32]);   // gate_tramp.S: x0 to x29 from in (but x18), the call, then x0 to x30 and the flags to out

typedef enum { SERVICE, TIMER, OBSERVED } gate_kind;
static gate_kind g_kind;
static int g_argument;
static uint64_t g_returns_to;

static void answer(uint64_t *regs) {
    int first = g_kind == TIMER ? g_argument : 0, count = g_kind == SERVICE ? 8 : g_kind == TIMER ? 1 : 0;
    for (int i = first; i < first + count; i++) regs[i] = 0x5157000000000000u + (uint64_t)i;
}
uint64_t gate_dispatch(uint64_t returns_to, uint64_t *regs) {
    g_returns_to = returns_to;
    answer(regs);
    uint64_t x0 = regs[0];
    __asm__ volatile("mov x9, #0xdead\n mov x10, x9\n mov x11, x9\n mov x12, x9\n mov x13, x9\n mov x14, x9\n mov x15, x9\n mov x16, x9\n mov x17, x9\n"
                     "msr nzcv, xzr" ::: "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc");
    return x0;
}
void dm_thread_returned(void) { abort(); }
void unimpl_c(void) { abort(); }

static bool holds(uint64_t seed) {
    uint64_t in[30], want[32], out[32];
    for (uint64_t i = 0; i < 30; i++) in[i] = 0xA000000000000000u | i << 32 | seed;
    memcpy(want, in, sizeof in);
    answer(want);
    gate_call(in, out);
    want[30] = g_returns_to; want[31] = 0x60000000;   // (gate_tramp.S sets Z and C before the call)
    out[18] = want[18];                               // Darwin's own register
    return !memcmp(out, want, sizeof want);
}

int main(int argc, char **argv) {
    static const char *const names[] = {[SERVICE] = "svc", [TIMER] = "cntpct", [OBSERVED] = "obs"};
    int gates = 0, failed = 0;
    for (int f = 1; f < argc; f++) {
        FILE *table = fopen(argv[f], "r");
        char kind[16]; unsigned site;
        while (table && fscanf(table, "%*x %15s %d %x", kind, &g_argument, &site) == 3) {
            for (g_kind = SERVICE; g_kind <= OBSERVED && strcmp(kind, names[g_kind]); g_kind++) {}
            bool good = g_kind <= OBSERVED && holds((uint64_t)gates++);
            if (!good) { printf("FAIL %s gate of %#x\n", kind, site); failed++; }
        }
        if (table) fclose(table);
    }
    printf("GATEFN %s gates=%d failed=%d\n", failed || !gates ? "FAIL" : "OK", gates, failed);
    return failed || !gates;
}
