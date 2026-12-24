// link: host/hle/hle.c
// What the modules' references become (runtime/loader.c with hle/hle.c), on made-up modules: Horizon's binding order, weak references, stubs for what
// nobody has; and the gates of rewritten code.
#include "../runtime/loader.c"
#include "../hle/hle_misc.c"

struct dm_flags g_flag;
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

enum { DEFINED = 1, GLOBAL = 0x10, WEAK = 0x20, HIDDEN = 2 };
static const char g_names[] = "\0malloc\0foo\0bar\0baz\0optional\0host_function\0missing";
enum { MALLOC = 1, FOO = 8, BAR = 12, BAZ = 16, OPTIONAL = 20, HOST = 29, MISSING = 43 };
#define HERE(name, at) {.st_name = name, .st_info = GLOBAL, .st_shndx = DEFINED, .st_value = at}
#define WANTS(name, how) {.st_name = name, .st_info = how}
static _Alignas(16) uint8_t g_memory[3][4096];
static Elf64_Dyn g_dynamic[3][3];
static void module(int i, const char *name, const Elf64_Sym *symbols, unsigned n) {   // a slot at 0x200 + 8 k for symbol k
    Elf64_Rela *r = (Elf64_Rela *)(g_memory[i] + 0x300);
    for (uint64_t k = 1; k < n; k++) r[k - 1] = (Elf64_Rela){.r_offset = 0x200 + 8 * k, .r_info = k << 32 | R_AARCH64_GLOB_DAT};
    g_dynamic[i][0] = (Elf64_Dyn){.d_tag = DT_RELA, .d_un.d_ptr = 0x300};
    g_dynamic[i][1] = (Elf64_Dyn){.d_tag = DT_RELASZ, .d_un.d_val = (n - 1) * sizeof(Elf64_Rela)};
    g_mod[i] = (module_t){.base = g_memory[i], .size = sizeof g_memory[i], .symtab = symbols, .strtab = g_names, .nsym = n, .dyn = g_dynamic[i]};
    strlcpy(g_mod[i].name, name, sizeof g_mod[i].name);
}
static uint64_t slot(int i, int k) { return *(uint64_t *)(g_memory[i] + 0x200 + 8 * k); }
static uint64_t at(int i, uint64_t offset) { return (uint64_t)g_memory[i] + offset; }

static void binding(void) {
    static const Elf64_Sym in_main[] = {{0}, HERE(MALLOC, 0x10), WANTS(FOO, GLOBAL), HERE(BAR, 0x20), {.st_name = BAZ, .st_shndx = DEFINED, .st_value = 0x30},
                                        WANTS(OPTIONAL, WEAK), WANTS(HOST, WEAK), WANTS(MISSING, GLOBAL), WANTS(MISSING, WEAK)};
    static const Elf64_Sym in_sdk[] = {{0}, HERE(MALLOC, 0x40), HERE(FOO, 0x50), {.st_name = BAR, .st_info = GLOBAL, .st_other = HIDDEN, .st_shndx = DEFINED, .st_value = 0x60}, HERE(BAZ, 0x70)};
    static const Elf64_Sym in_subsdk[] = {{0}, HERE(FOO, 0x80), WANTS(BAZ, GLOBAL)};
    module(0, "main", in_main, 9);
    module(1, "sdk", in_sdk, 5);
    module(2, "subsdk0", in_subsdk, 3);
    g_nmod = 3;
    for (int i = 0; i < 3; i++) relocate(&g_mod[i]);
    CHECK(slot(1, 1) == at(0, 0x10) && slot(0, 2) == at(2, 0x80));       // the first of main, subsdk0, sdk that has it
    CHECK(slot(1, 3) == at(1, 0x60) && slot(2, 2) == at(1, 0x70));       // a hidden symbol is its module's own; a local one nobody else's
    CHECK(slot(0, 5) == 0 && slot(0, 6) == (uint64_t)host_function && slot(0, 7) == (uint64_t)unimpl_stubs && slot(0, 8) == 0);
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
    binding();
    gates();
    module_list();
    printf("t_imports: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
