// Loads the game's modules as the console's rtld does: maps the images, binds their symbols across each other, gives the taken-over ones to the host.
// Code is read + execute as soon as it is in place; the loader itself writes only data (on iOS the code is part of the signed app).
#include <TargetConditionals.h>
#include <sys/mman.h>
#include "dm.h"
#include "hle.h"
#include "rodata_seal.h"

enum { PAGE = 0x4000 };
struct elf_sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct elf_dyn { int64_t tag; uint64_t value; };
struct elf_rela { uint64_t offset, info; int64_t addend; };
enum { DT_PLTRELSZ = 2, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8, DT_INIT = 12, DT_JMPREL = 23, DT_RELRSZ = 35, DT_RELR = 36 };
enum { R_JUMP_SLOT = 1026, R_RELATIVE = 1027 };
enum { STB_LOCAL = 0, STB_WEAK = 2, SHN_COMMON = 0xfff2 };

module_t g_mod[MAX_MOD];
int g_nmod;
dm_slot g_key18, g_keytls, g_keytlr, g_keygate;
static dm_slot *const g_keys[4] = {&g_key18, &g_keytls, &g_keytlr, &g_keygate};   // in the order of module_t.key_idx
static const hle_force_ent *g_force; static unsigned g_nforce;

// ---------- Symbols ----------
static uint32_t name_hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }
// The place of name in the table: its symbol, or the empty place it would take
static uint32_t *hash_place(const module_t *m, const char *name) {
    unsigned at = name_hash(name) & m->symh_mask;
    while (m->symh[at] && strcmp(m->strtab + m->symtab[m->symh[at]].name, name)) at = (at + 1) & m->symh_mask;
    return &m->symh[at];
}
static void index_symbols(module_t *m) {
    unsigned size = 16; while (size < m->nsym * 2) size <<= 1;
    m->symh = calloc(size, sizeof *m->symh); m->symh_mask = size - 1;
    for (unsigned i = 1; i < m->nsym; i++) {
        if (!m->symtab[i].shndx) continue;
        uint32_t *at = hash_place(m, m->strtab + m->symtab[i].name);
        if (!*at) *at = i;
    }
}
static const struct elf_sym *definition(const module_t *m, const char *name) { uint32_t i = *hash_place(m, name); return i ? &m->symtab[i] : NULL; }
void *module_sym(module_t *m, const char *name) { const struct elf_sym *s = definition(m, name); return s ? m->base + s->value : NULL; }
void *guest_sym(const char *name) {
    for (int i = 0; i < g_nmod; i++) { void *p = module_sym(&g_mod[i], name); if (p) return p; }
    return NULL;
}
module_t *module_of(const void *p) {
    for (int i = 0; i < g_nmod; i++) if ((const uint8_t *)p >= g_mod[i].base && (const uint8_t *)p < g_mod[i].base + g_mod[i].size) return &g_mod[i];
    return NULL;
}

// rtld's order: main, then subsdk0-9, then sdk; the first module that defines the name with a non-local binding wins, even over the referring
// module's own. A reference of hidden or protected visibility stays in its module
static int bind_rank(const module_t *m) { return !strcmp(m->name, "main") ? 0 : !strcmp(m->name, "sdk") ? 2 : 1; }
static uint64_t bind(module_t *m, const struct elf_sym *s) {
    const char *name = m->strtab + s->name;
    for (unsigned i = 0; i < g_nforce; i++) if (!strcmp(g_force[i].name, name)) return (uint64_t)dm_hwrap(g_force[i].fn);
    if (s->other & 3) { if (s->shndx) return (uint64_t)m->base + s->value; }
    else for (int rank = 0; rank < 3; rank++) for (int i = 0; i < g_nmod; i++) {
        const struct elf_sym *d = bind_rank(&g_mod[i]) == rank ? definition(&g_mod[i], name) : NULL;
        if (d && d->info >> 4 != STB_LOCAL && d->shndx != SHN_COMMON) return (uint64_t)g_mod[i].base + d->value;
    }
    return resolve_import(m, name, s->info >> 4 == STB_WEAK);
}

// ---------- Relocation ----------
static uint64_t dynamic(const module_t *m, int64_t tag) {
    for (const struct elf_dyn *d = m->dyn; d->tag; d++) if (d->tag == tag) return d->value;
    return 0;
}
static void relocate_table(module_t *m, uint64_t at, uint64_t bytes) {
    const struct elf_rela *r = (const struct elf_rela *)(m->base + at);
    for (const struct elf_rela *end = r + bytes / sizeof *r; r < end; r++) {
        uint64_t *where = (uint64_t *)(m->base + r->offset); uint32_t type = (uint32_t)r->info;
        if (type == R_RELATIVE) *where = (uint64_t)m->base + (uint64_t)r->addend;
        else *where = bind(m, &m->symtab[r->info >> 32]) + (type == R_JUMP_SLOT ? 0 : (uint64_t)r->addend);
    }
}
// DT_RELR: an even word is a slot's offset, an odd one a bitmap of the 63 slots after it. Each slot holds its address in the image
static void relocate_packed(module_t *m) {
    const uint64_t *e = (const uint64_t *)(m->base + dynamic(m, DT_RELR)), n = dynamic(m, DT_RELRSZ) / 8; uint64_t at = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (!(e[i] & 1)) { *(uint64_t *)(m->base + e[i]) += (uint64_t)m->base; at = e[i] + 8; continue; }
        for (uint64_t bits = e[i] >> 1, slot = at; bits; bits >>= 1, slot += 8) if (bits & 1) *(uint64_t *)(m->base + slot) += (uint64_t)m->base;
        at += 63 * 8;
    }
}

// ---------- The product's tables ----------
static FILE *open_table(const char *dir, const module_t *m, const char *kind) {
    char path[1024]; snprintf(path, sizeof path, "%s/%s.%s.tsv", dir, m->name, kind);
    FILE *f = fopen(path, "r"); if (!f) die("cannot open %s: build the product with tools/build_product.sh", path);
    return f;
}
static void read_layout(module_t *m, const char *dir) {
    uint64_t rewriter = 0, android = 0; char line[256], key[32]; unsigned long long v;
    const struct { const char *name; uint64_t *value; } fields[] = {
        {"PATCH_OFF", &m->patch_off}, {"KEY_PAGE_OFF", &m->key_page_off}, {"TEXT_END", &m->text_end}, {"RO_OFF", &m->ro_off},
        {"DATA_OFF", &m->data_off},
        {"KEY_K18_IDX", &m->key_idx[0]}, {"KEY_KTLS_IDX", &m->key_idx[1]}, {"KEY_KTLR_IDX", &m->key_idx[2]}, {"KEY_KGATE_IDX", &m->key_idx[3]},
        {"REWRITER", &rewriter}, {"TARGET_ANDROID", &android}};
    FILE *f = open_table(dir, m, "fixups");
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "# %31s %llx", key, &v) != 2) die("%s: the fixups table has a line this host does not know: %s", m->name, line);
        for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) if (!strcmp(key, fields[i].name)) *fields[i].value = v;
    }
    fclose(f);
#ifdef __APPLE__
    if (android) die("%s: this product is for Android", m->name);
#else
    if (!android) die("%s: this product is for Apple (DM_TARGET=android tools/build_product.sh)", m->name);
#endif
#ifdef DM_REWRITER_STAMP
    if (rewriter != (uint64_t)DM_REWRITER_STAMP)
        LOG("[red] %s: made by another rewriter or other rules than this host's: rebuild it with tools/build_product.sh", m->name);
#endif
}
static void register_gates(module_t *m, const char *dir) {
    char line[256], kind[16]; unsigned long ret, orig; int arg;
    FILE *f = open_table(dir, m, "gates");
    while (fgets(line, sizeof line, f)) if (sscanf(line, "%lx %15s %d %lx", &ret, kind, &arg, &orig) == 4)
        gate_register((uint64_t)m->base + ret, kind, arg, orig);
    fclose(f);
}

// ---------- Mapping ----------
static void protect(module_t *m, uint64_t at, uint64_t size, int how) {
    if (mprotect(m->base + at, size, how)) die("%s: mprotect +%#llx failed", m->name, (unsigned long long)at);
}
#if TARGET_OS_IPHONE
// iOS runs only signed code: the image is compiled into the app (ios/tools/gen_embed.py), its code as two sections of __TEXT and the rest as a segment
// of its own. They are remapped to one range at the image's own offsets, the code sharing the signed pages, the data copied when written
#include <mach/mach.h>
static uint64_t remap(module_t *m, uint64_t at, const char *segment, const char *section, boolean_t copy) {
    unsigned long size = 0; const uint8_t *from = getsectiondata(&_mh_execute_header, segment, section, &size);
    vm_address_t to = (vm_address_t)m->base + at; vm_prot_t now, most;
    if (!from || size % PAGE || vm_remap(mach_task_self(), &to, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(),
                                         (vm_address_t)from, copy, &now, &most, VM_INHERIT_NONE))
        die("%s: the app's section %s,%s cannot be mapped", m->name, segment, section);
    return size;
}
static void map_image(module_t *m, const char *dir) {
    (void)dir; char head[17], data[17], patch[17]; unsigned long patch_size = 0; vm_address_t base = 0;
    snprintf(head, sizeof head, "__dm%sx0", m->name); snprintf(data, sizeof data, "__DM%sW", m->name);
    snprintf(patch, sizeof patch, "__dm%sx1", m->name);
    getsectiondata(&_mh_execute_header, "__TEXT", patch, &patch_size);
    m->size = m->patch_off + patch_size;
    if (vm_allocate(mach_task_self(), &base, m->size, VM_FLAGS_ANYWHERE)) die("%s: no address space for %zu bytes", m->name, m->size);
    m->base = (uint8_t *)base;
    uint64_t at = remap(m, 0, "__TEXT", head, FALSE); at += remap(m, at, data, "__img", TRUE);
    if (at != m->patch_off) die("%s: the app's sections and the fixups table disagree", m->name);
    remap(m, at, "__TEXT", patch, FALSE);
}
#else
static void map_image(module_t *m, const char *dir) {
    char path[1024]; snprintf(path, sizeof path, "%s/%s.patched.bin", dir, m->name);
    FILE *f = fopen(path, "rb"); if (!f || fseek(f, 0, SEEK_END)) die("cannot open %s", path);
    size_t bytes = (size_t)ftell(f); rewind(f);
    m->size = (bytes + PAGE - 1) & ~(size_t)(PAGE - 1);
    m->base = mmap(NULL, m->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m->base == MAP_FAILED || fread(m->base, 1, bytes, f) != bytes) die("cannot read %s", path);
    fclose(f);
    protect(m, 0, (m->text_end + PAGE - 1) & ~(uint64_t)(PAGE - 1), PROT_READ | PROT_EXEC);
    protect(m, m->patch_off, m->size - m->patch_off, PROT_READ | PROT_EXEC);
}
#endif
// The page the rewritten code reads its slots' offsets from
static void fill_key_page(module_t *m) {
    uint64_t *page = (uint64_t *)(m->base + m->key_page_off);
    memset(page, 0, PAGE);
    for (int i = 0; i < 4; i++) page[m->key_idx[i]] = (uint64_t)*g_keys[i] * 8;
    protect(m, m->key_page_off, PAGE, PROT_READ);
}
// The thread library's layout is not a documented interface: what a slot is given must be where the rewritten code reads it
static void check_slots(void) {
    dm_slot_set(g_key18, g_mod);
    if (((void **)dm_slot_base())[g_key18] != g_mod) die("unexpected thread slot layout");
    dm_slot_set(g_key18, NULL);
}
static void parse_dynamic(module_t *m) {
    const uint8_t *mod0 = m->base + *(const uint32_t *)(m->base + 4);
    m->dyn = (const struct elf_dyn *)(mod0 + *(const int32_t *)(mod0 + 4));
    m->symtab = (const struct elf_sym *)(m->base + dynamic(m, DT_SYMTAB)); m->strtab = (const char *)m->base + dynamic(m, DT_STRTAB);
    m->nsym = (unsigned)((dynamic(m, DT_STRTAB) - dynamic(m, DT_SYMTAB)) / sizeof *m->symtab);   // (the string table follows the symbols)
    m->init = dynamic(m, DT_INIT);
}

void load_modules(const char *dir, const char *names) {
    for (int i = 0; i < 4; i++) if (dm_slot_create(g_keys[i])) die("cannot create the thread slots");
    check_slots();
    unsigned long bytes; g_force = DM_TABLE_GET(swforce, &bytes); g_nforce = (unsigned)(bytes / sizeof *g_force);
    char list[128]; strlcpy(list, names, sizeof list);
    for (char *rest, *name = strtok_r(list, " ", &rest); name; name = strtok_r(NULL, " ", &rest), g_nmod++) {
        module_t *m = &g_mod[g_nmod]; strlcpy(m->name, name, sizeof m->name);
        read_layout(m, dir); map_image(m, dir); fill_key_page(m); parse_dynamic(m); index_symbols(m); register_gates(m, dir);
        LOG("%s: base %p size %#zx", m->name, m->base, m->size);
    }
    for (module_t *m = g_mod; m < g_mod + g_nmod; m++) {
        relocate_table(m, dynamic(m, DT_RELA), dynamic(m, DT_RELASZ)); relocate_table(m, dynamic(m, DT_JMPREL), dynamic(m, DT_PLTRELSZ));
        relocate_packed(m);
        uint64_t lo, hi;
        if (dm_rodata_seal(m->base, m->text_end, m->ro_off, m->data_off, m->key_page_off, &lo, &hi)) die("%s: rodata mprotect failed", m->name);
    }
}
void run_module_inits(void) {
    for (int i = 0; i < g_nmod; i++) if (g_mod[i].init) ((void (*)(void))(g_mod[i].base + g_mod[i].init))();
}
