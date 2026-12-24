// What the game's modules reach instead of the console: host functions by name, named stubs for what nobody provides, and the gates the rewriter put in
// place of every svc and system counter read.
#include "hle_local.h"

// ---------- Imports ----------
enum { MAX_STUBS = 4096 };                 // = the .rept count in entry.S
extern uint64_t unimpl_stubs[MAX_STUBS];   // entry.S: the k-th calls unimpl_c(k, registers)
static const char *g_stub_name[MAX_STUBS];
static bool g_stub_called[MAX_STUBS];
static unsigned g_stubs;

uint64_t unimpl_c(unsigned stub, uint64_t *regs) {
    if (g_stub_called[stub]) return 0;
    g_stub_called[stub] = true;
    uint64_t caller = DM_UNIMPL_GUEST_RA();
    module_t *m = module_of((void *)caller);
    LOG("[red] %s is not implemented (x0=%#llx x1=%#llx x2=%#llx), called from %s+%#llx: returns 0", g_stub_name[stub], regs[0], regs[1], regs[2],
        m ? m->name : "?", m ? caller - (uint64_t)m->base : caller);
    return 0;
}

// The host function of that name; else 0 for a weak reference (its callers test for it, as with the console's rtld) and a stub for any other
uint64_t resolve_import(module_t *m, const char *name, int weak) {
    (void)m;
    static const hle_ent *table;
    static unsigned long bytes;
    if (!table) table = DM_TABLE_GET(swhle, &bytes);
    for (unsigned i = 0; i < bytes / sizeof *table; i++)
        if (!strcmp(table[i].name, name)) return (uint64_t)dm_hwrap(table[i].fn);
    if (weak) return 0;
    unsigned k = 0;
    while (k < g_stubs && strcmp(g_stub_name[k], name)) k++;
    if (k == MAX_STUBS) die("more than %d missing imports", MAX_STUBS);
    if (k == g_stubs) g_stub_name[g_stubs++] = name;
    return (uint64_t)&unimpl_stubs[k];
}

void stubs_report(void) { LOG("stubs=%u", g_stubs); }

void *sdk_symbol(const char *name) {
    void *p = guest_sym(name);
    if (!p) die("the SDK has no %s", name);
    return p;
}

// The call counter is gone; loader.c and cmdchan.c still call it
void *hlecount_wrap(const char *kind, const char *name, void *fn) { (void)kind; (void)name; return fn; }
void hlecount_seal(void) {}
void hlecount_flush(void) {}

// ---------- Gates ----------
// A gate is known by the address it returns to. Open addressing, at most a quarter full
typedef enum { GATE_FREE, GATE_SVC, GATE_COUNTER, GATE_OBSERVE } gate_kind;
typedef struct { uint64_t ret; gate_kind kind; int arg; uint64_t orig; } gate;   // arg: svc number | the counter's register | observation number
enum { GATE_BITS = 10, GATE_SLOTS = 1 << GATE_BITS };
static gate g_gate[GATE_SLOTS];
static void (*g_observer[OBS_MAX])(const uint64_t *regs);

static unsigned gate_next(unsigned i) { return (i + 1) & (GATE_SLOTS - 1); }
static unsigned gate_slot(uint64_t ret) {
    unsigned i = (unsigned)(((ret >> 2) * 0x9E3779B97F4A7C15ull) >> (64 - GATE_BITS));
    while (g_gate[i].kind != GATE_FREE && g_gate[i].ret != ret) i = gate_next(i);
    return i;
}

static gate_kind gate_kind_of(const char *name) {
    if (!strcmp(name, "svc")) return GATE_SVC;
    if (!strcmp(name, "cntpct")) return GATE_COUNTER;
    if (!strcmp(name, "obs")) return GATE_OBSERVE;
    die("unknown gate kind %s", name);
}

void gate_register(uint64_t ret, const char *kind, int arg, uint64_t orig) {
    static int count;
    gate g = {ret, gate_kind_of(kind), arg, orig};
    if (g.kind == GATE_OBSERVE && (arg <= 0 || arg >= OBS_MAX)) die("observation gate number out of range: %d", arg);
    if (++count > GATE_SLOTS / 4) die("more than %d gates", GATE_SLOTS / 4);
    g_gate[gate_slot(ret)] = g;
}

void gate_obs_set(int id, void (*fn)(const uint64_t *regs)) {
    if (id <= 0 || id >= OBS_MAX) die("observation gate number out of range: %d", id);
    g_observer[id] = fn;
}

static uint64_t svc_gate(const gate *g, uint64_t *regs) {
    module_t *m = module_of((void *)g->ret);
    uint64_t pc = m ? (uint64_t)m->base + g->orig : g->orig;   // the svc instruction itself
    thr_svc_enter(regs, pc);
    uint64_t r = svc_dispatch(g->arg, regs, pc);
    thr_svc_exit();
    return r;
}

uint64_t gate_dispatch(uint64_t ret, uint64_t *regs) {
    const gate *g = &g_gate[gate_slot(ret)];
    switch (g->kind) {
    case GATE_SVC: return svc_gate(g, regs);
    case GATE_COUNTER: return regs[g->arg] = guest_ns() * 12 / 625;   // 19.2 MHz
    case GATE_OBSERVE:
        if (g_observer[g->arg]) g_observer[g->arg](regs);
        return 0;
    case GATE_FREE: break;
    }
    die("unknown gate at %#llx", ret);
}
