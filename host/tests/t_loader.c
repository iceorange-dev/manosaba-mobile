// link: host/runtime/plat_apple.c host/runtime/hstack.c host/runtime/hstack.S
// The loader's symbol binding and relocation on modules made here: rtld's order, visibility, weak imports, takeovers, packed relocations.
#include "../runtime/loader.c"
#include "check.h"
struct dm_flags g_flag;
static int asked_weak = -1;
uint64_t resolve_import(module_t *m, const char *name, int weak) { (void)m; asked_weak = weak; return strcmp(name, "from_host") ? 0 : 0x77; }
void gate_register(uint64_t ret, const char *kind, int arg, uint64_t orig) { (void)ret; (void)kind; (void)arg; (void)orig; }
HLE_FORCE("taken", "for this test", int, host_taken, void) { return 5; }

enum { GLOBAL = 0x10, WEAK = 0x20, LOCAL = 0x00, PROTECTED = 3 };
static _Alignas(16) uint8_t g_image[3][0x1000];
static const char g_names[] = "\0both\0own\0from_host\0taken\0hidden\0nowhere";
#define NAME(text) ((uint32_t)(strstr_in(text)))
static size_t strstr_in(const char *text) {
    for (size_t i = 1; i < sizeof g_names; i++) if (g_names[i - 1] == 0 && !strcmp(g_names + i, text)) return i; return 0;
}
static void add(module_t *m, struct elf_sym *table, const char *name, uint8_t info, uint8_t other, uint64_t value) {
    table[m->nsym++] = (struct elf_sym){.name = NAME(name), .info = info, .other = other, .shndx = value != 0, .value = value};
}
int main(void) {
    static struct elf_sym symbols[3][8]; static const char *const names[] = {"main", "sdk", "subsdk0"};
    for (g_nmod = 0; g_nmod < 3; g_nmod++) {
        g_mod[g_nmod] = (module_t){.base = g_image[g_nmod], .size = 0x1000, .symtab = symbols[g_nmod], .strtab = g_names, .nsym = 1};
        strcpy(g_mod[g_nmod].name, names[g_nmod]);
    }
    module_t *app = &g_mod[0], *sdk = &g_mod[1], *sub = &g_mod[2];
    add(sdk, symbols[1], "both", GLOBAL, 0, 0x100); add(sub, symbols[2], "both", GLOBAL, 0, 0x200);
    add(sdk, symbols[1], "own", LOCAL, 0, 0x110); add(sdk, symbols[1], "hidden", GLOBAL, PROTECTED, 0x120);
    add(app, symbols[0], "hidden", GLOBAL, 0, 0x130);
    add(sdk, symbols[1], "both", GLOBAL, 0, 0x140);   // a second definition is not taken
    add(app, symbols[0], "both", GLOBAL, 0, 0); add(app, symbols[0], "from_host", WEAK, 0, 0); add(app, symbols[0], "taken", GLOBAL, 0, 0);
    add(app, symbols[0], "own", GLOBAL, 0, 0); add(app, symbols[0], "nowhere", WEAK, 0, 0);
    for (int i = 0; i < 3; i++) index_symbols(&g_mod[i]);
    unsigned long bytes; g_force = DM_TABLE_GET(swforce, &bytes); g_nforce = (unsigned)(bytes / sizeof *g_force);

    CHECK(bind(app, &symbols[0][2]) == (uint64_t)sub->base + 0x200, "subsdk0's definition comes before sdk's");
    CHECK(bind(sdk, &symbols[1][1]) == (uint64_t)sub->base + 0x200, "even over the referring module's own");
    CHECK(bind(sdk, &symbols[1][3]) == (uint64_t)sdk->base + 0x120, "a protected one stays in its module");
    CHECK(bind(app, &symbols[0][5]) == 0 && asked_weak == 0, "a local definition is no other module's");
    CHECK(bind(app, &symbols[0][3]) == 0x77, "the host's when no module defines it");
    CHECK(bind(app, &symbols[0][6]) == 0 && asked_weak == 1, "an absent weak import stays 0");
    CHECK(bind(app, &symbols[0][4]) == (uint64_t)dm_hwrap(host_taken), "a takeover, in its wrapper");
    CHECK(guest_sym("both") == sdk->base + 0x100 && module_sym(sdk, "nowhere") == NULL && module_of(sub->base + 8) == sub && !module_of(names),
        "lookups");

    struct elf_dyn dynamic[] = {{DT_RELA, 0x800}, {DT_RELASZ, 3 * sizeof(struct elf_rela)}, {DT_RELR, 0x900}, {DT_RELRSZ, 24}, {0, 0}};
    app->dyn = dynamic;
    const struct elf_rela rela[] = {{0x10, R_RELATIVE, 0x40}, {0x18, 2ull << 32 | 1025, 8}, {0x20, 2ull << 32 | R_JUMP_SLOT, 8}};
    memcpy(app->base + 0x800, rela, sizeof rela);
    // 0x100; 0x108 and 0x118; 63 words on, 0x300
    const uint64_t relr[] = {0x100, 1 | 1 << 1 | 1 << 3, 1 | 1 << 1}; memcpy(app->base + 0x900, relr, sizeof relr);
    const uint64_t packed[] = {0x100, 0x108, 0x118, 0x300}, *slot = (const uint64_t *)app->base;
    for (int i = 0; i < 4; i++) *(uint64_t *)(app->base + packed[i]) = 0x1000 + (uint64_t)i;
    relocate_table(app, 0x800, sizeof rela); relocate_packed(app);
    CHECK(slot[2] == (uint64_t)app->base + 0x40 && slot[3] == (uint64_t)sub->base + 0x208 && slot[4] == (uint64_t)sub->base + 0x200,
        "relative, symbol + addend, jump slot");
    for (int i = 0; i < 4; i++) CHECK(slot[packed[i] / 8] == (uint64_t)app->base + 0x1000 + (uint64_t)i, "packed slot %#llx", (unsigned long long)packed[i]);
    CHECK(slot[0x110 / 8] == 0 && slot[0x120 / 8] == 0, "the slots between are left alone");
    return checked();
}
