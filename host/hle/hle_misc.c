// Small services: the user, add-on content, the error applet, the word filter, and what the SDK asks about its own modules.
#include "hle_local.h"

// ---------- nn::account: one local user, always signed in ----------
typedef struct { uint64_t v[2]; } user_id;
typedef struct { user_id user; uint64_t open; } user_handle;
static const user_id k_user = {{0x78626c0000000001, 0x53574e4154495645}};   // (any but 0)

HLE_FORCE("_ZN2nn7account13ListOpenUsersEPiPNS0_3UidEi", "the local user", Result, user_list, int *count, user_id *out, int max) {
    *count = max > 0;
    if (max > 0) *out = k_user;
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account16ShowUserSelectorEPNS0_3UidERKNS0_21UserSelectionSettingsE", "the local user", Result, user_select, user_id *out) {
    *out = k_user;
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", "the local user", unsigned, user_preselected, user_handle *out) {
    *out = (user_handle){k_user, 1};
    return 1;
}
HLE_FORCE("_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE", "the handle holds the id", Result, user_open, user_handle *out, const user_id *id) {
    *out = (user_handle){*id, 1};
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", "the id in the handle", Result, user_get_id, user_id *out, const user_handle *h) {
    *out = h->user;
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE", "33 bytes of UTF-8", Result, user_nickname, char *out) {
    strncpy(out, "Player", 33);
    return RES_OK;
}

// ---------- Add-on content: the game has none; it aborts when the event of its list is not initialized ----------
TAKEOVERS(k_add_on) = {
    ANSWER("_ZN2nn3aoc17CountAddOnContentEv", answer_zero),
    ANSWER("_ZN2nn3aoc16ListAddOnContentEPiii", answer_zero),
};
HLE_FORCE("_ZN2nn3aoc31GetAddOnContentListChangedEventEPNS_2os11SystemEventE", "never set", void, add_on_event, void *event) {
    hle_bind_system_event(event, 0);
}

HLE_FORCE("_ZN2nn3err9ShowErrorENS_6ResultE", "logged", void, error_show, Result r) {
    LOG("[red] the game shows an error: Result %#x (module %u, description %u)", r, r & 0x1ff, r >> 9 & 0x1fff);
}
HLE_FORCE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKcm", "no word is one", Result, words_check, void *filter, uint32_t *found, uint32_t patterns,
          const char **words, uint64_t n) {
    (void)filter; (void)patterns; (void)words;
    memset(found, 0, n * sizeof *found);
    return RES_OK;
}

// ---------- The modules: the SDK finds its own in the console's memory map, where the host's are not ----------
HLE_FORCE("_ZN2nn2ro13GetBufferSizeEPmPKv", "none is loaded while the game runs", Result, modules_buffer, size_t *out) { *out = 0; return RES_OK; }
HLE_FORCE("_ZN2nn2ro12LookupSymbolEPmPKc", "as dlsym", Result, modules_symbol, uint64_t *out, const char *name) {
    uint64_t p = (uint64_t)guest_sym(name);
    if (!p) return RES_FAIL;
    *out = p;
    return RES_OK;
}

// For the SDK's C++ unwinder: the module pc is in and where its eh_frame_hdr is (from the MOD0 header, offsets relative to it)
typedef struct { uint64_t base, size, eh_offset, eh_size; } exception_info;
HLE_FORCE("_ZN2nn2ro6detail16GetExceptionInfoEPNS1_13ExceptionInfoEm", "from the MOD0 header", uint32_t, modules_exception, exception_info *out, uint64_t pc) {
    const module_t *m = module_of((const void *)pc);
    if (!m) return 0;
    uint32_t mod0;
    int32_t eh[2];
    memcpy(&mod0, m->base + 4, sizeof mod0);
    memcpy(eh, m->base + mod0 + 0x10, sizeof eh);
    *out = (exception_info){(uint64_t)m->base, m->size, mod0 + (uint64_t)(int64_t)eh[0], (uint64_t)(eh[1] - eh[0])};
    return 1;
}

// nn::diag's list of modules: ModuleInfo entries from the front of the buffer, their paths and build ids from its end backward. Unity finds main by its
// path, which the linker leaves at the start of .rodata: {.., u32 length at +0x10, text}. The id is the module's GNU build id note
typedef struct { const char *path; uint64_t base, size; const uint8_t *id; uint64_t id_size, flags; } module_info;
_Static_assert(sizeof(module_info) == 0x30, "nn::diag::ModuleInfo");
static module_info g_info[MAX_MOD];

static module_info describe(const module_t *m) {
    enum { NOTE_BUILD_ID = 3 };
    const uint8_t *ro = m->base + m->ro_off;
    module_info info = {.path = (const char *)ro + 0x14, .base = (uint64_t)m->base, .size = m->size};
    const uint32_t *note = (const uint32_t *)ro, *end = (const uint32_t *)(m->base + m->size - 0x30);   // {name size, id size, type, "GNU", id}
    while (note < end && !(note[0] == 4 && note[2] == NOTE_BUILD_ID && !memcmp(&note[3], "GNU", 4))) note++;
    if (note < end) { info.id = (const uint8_t *)&note[4]; info.id_size = note[1]; }
    return info;
}
static int by_address(const void *a, const void *b) { const module_info *x = a, *y = b; return (x->base > y->base) - (x->base < y->base); }
static void describe_all(void) {
    for (int i = 0; i < g_nmod; i++) g_info[i] = describe(&g_mod[i]);
    qsort(g_info, (size_t)g_nmod, sizeof *g_info, by_address);
}
static const module_info *all_modules(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, describe_all);
    return g_info;
}
static size_t text_size(const module_info *m) { return strlen(m->path) + 1 + m->id_size; }

HLE_FORCE("_ZN2nn4diag40GetRequiredBufferSizeForGetAllModuleInfoEv", "for the loaded modules", size_t, modules_list_size, void) {
    size_t n = 0;
    for (int i = 0; i < g_nmod; i++) n += sizeof(module_info) + text_size(&all_modules()[i]);
    return n;
}
HLE_FORCE("_ZN2nn4diag16GetAllModuleInfoEPPNS0_10ModuleInfoEPvm", "the loaded modules", int, modules_list, module_info **out, uint8_t *buffer, size_t size) {
    module_info *entry = *out = (module_info *)buffer;
    uint8_t *text = buffer + size;
    for (int i = 0; i < g_nmod; i++) {
        const module_info *m = &all_modules()[i];
        if ((size_t)(text - (uint8_t *)entry) < sizeof *entry + text_size(m)) return i;
        *entry = *m;
        entry->path = strcpy((char *)(text -= strlen(m->path) + 1), m->path);
        entry->id = memcpy(text -= m->id_size, m->id, m->id_size);
        entry++;
    }
    return g_nmod;
}
