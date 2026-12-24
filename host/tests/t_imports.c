// link: host/hle/hle.c
// What a reference that no module defines becomes (hle/hle.c): the host's function, nothing for a weak one, else a stub; the gates of rewritten code; the
// list of modules the SDK reads. The binding between modules: t_loader.c
#include "../hle/hle_misc.c"

module_t g_mod[MAX_MOD]; int g_nmod = 3;
void *guest_sym(const char *name) { (void)name; return NULL; }
module_t *module_of(const void *p) { for (int i = 0; i < 3; i++) if ((const uint8_t *)p >= g_mod[i].base && (const uint8_t *)p < g_mod[i].base + g_mod[i].size) return &g_mod[i]; return NULL; }
uint64_t unimpl_stubs[4096];
void *dm_hwrap(void *fn) { return fn; }
void hle_bind_system_event(void *event, int autoclear) { (void)event; (void)autoclear; }
uint64_t answer_zero(void) { return 0; }
uint64_t guest_ns(void) { return 625; }
static int g_number;
static uint64_t g_pc, g_entered;
uint64_t svc_dispatch(int number, uint64_t *regs, uint64_t pc) { (void)regs; g_number = number; g_pc = pc; return 7; }
void thr_svc_enter(uint64_t *regs, uint64_t pc) { (void)regs; g_entered = pc; }
void thr_svc_exit(void) { g_entered = 0; }
uint64_t gate_dispatch(uint64_t ret, uint64_t *regs);
HLE("host_function", int, host_function, void) { return 7; }

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static _Alignas(16) uint8_t g_memory[3][4096];
static uint64_t at(int i, uint64_t offset) { return (uint64_t)g_memory[i] + offset; }

static void imports(void) {
    CHECK(resolve_import(&g_mod[0], "host_function", 1) == (uint64_t)host_function && resolve_import(&g_mod[0], "missing", 1) == 0);
    CHECK(resolve_import(&g_mod[0], "missing", 0) == (uint64_t)unimpl_stubs && resolve_import(&g_mod[1], "missing", 0) == (uint64_t)unimpl_stubs);
}
static void observed(const uint64_t *regs) { g_number = (int)regs[0]; }
static void gates(void) {
    uint64_t regs[32] = {0};
    gate_register(at(0, 0x104), "svc", 0x26, 0x100);
    gate_register(at(0, 0x204), "cntpct", 21, 0x200);
    gate_register(at(0, 0x304), "obs", 3, 0x300);
    CHECK(gate_dispatch(at(0, 0x104), regs) == 7 && g_number == 0x26 && g_pc == at(0, 0x100) && !g_entered);   // told where the svc is in its module
    CHECK(gate_dispatch(at(0, 0x204), regs) == 12 && regs[21] == 12);
    gate_obs_set(3, observed);
    regs[0] = 99;
    CHECK(gate_dispatch(at(0, 0x304), regs) == 0 && g_number == 99);
}
static void module_list(void) {   // what the SDK reads of the modules: entries by address from the front of the buffer, paths and ids from its end
    static const uint32_t note[] = {4, 8, 3, 0x554e47, 0x03020100, 0x07060504};
    for (int i = 0; i < 3; i++) {
        g_mod[i].ro_off = 0x800;
        strcpy((char *)g_memory[i] + 0x814, (const char *[]){"C:/game.nss", "nnSdk", "sub"}[i]);
        memcpy(g_memory[i] + 0x900, note, sizeof note);
    }
    module_info *list = NULL;
    static _Alignas(8) uint8_t buffer[512];
    size_t size = modules_list_size();
    CHECK(size == 3 * (0x30 + 8 + 1) + 11 + 5 + 3 && modules_list(&list, buffer, size) == 3 && (uint8_t *)list == buffer);
    for (int i = 0; i < 3; i++) CHECK(list[i].base == at(i, 0) && list[i].id_size == 8 && !memcmp(list[i].id, note + 4, 8));
    CHECK(!strcmp(list[0].path, "C:/game.nss") && !strcmp(list[2].path, "sub") && modules_list(&list, buffer, 0x80) == 1);
}
int main(void) {
    for (int i = 0; i < 3; i++) g_mod[i] = (module_t){.base = g_memory[i], .size = sizeof g_memory[i]};
    imports();
    gates();
    module_list();
    printf("t_imports: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
