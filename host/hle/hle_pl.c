// nn::pl: the console's shared fonts. Its service decrypts them into memory the application reads; here they come from the files the player dumped, one
// *.bfttf a font: every 4 bytes XORed with a key, the first two words (magic, size) left out of the font.
#include "hle_local.h"
#include <sys/stat.h>

enum { FONTS = 6, FONT_MAGIC = 0x18029a7f, FONT_KEY = 0x06186249, FONT_KEY_SWAPPED = 0x49621806, FONT_MAGIC_SWAPPED = 0x7f9a0218 };
static const char *const k_font[FONTS] = {   // by nn::pl::SharedFontType
    "nintendo_udsg-r_std_003", "nintendo_udsg-r_org_zh-cn_003", "nintendo_udsg-r_ext_zh-cn_003", "nintendo_udjxh-db_zh-tw_003",
    "nintendo_udsg-r_ko_003", "nintendo_ext_003",
};
typedef struct { uint8_t *data; size_t size; } font;

static font read_font(const char *path) {
    FILE *f = fopen(path, "rb");
    struct stat st;
    if (!f || fstat(fileno(f), &st)) die("the console's font %s is missing", path);
    font r = {malloc((size_t)st.st_size), (size_t)st.st_size};
    if (fread(r.data, 1, r.size, f) != r.size) die("%s cannot be read", path);
    fclose(f);
    return r;
}
// The words come in either byte order, depending on the tool that dumped them; the magic tells which. 0 when it is neither
static size_t font_decrypt(uint32_t *words, size_t bytes) {
    if (bytes < 8) return 0;
    bool swapped = (words[0] ^ FONT_KEY_SWAPPED) == FONT_MAGIC_SWAPPED;
    if (!swapped && (words[0] ^ FONT_KEY) != FONT_MAGIC) return 0;
    size_t n = bytes / 4 - 2;
    for (size_t i = 0; i < n; i++) words[i] = swapped ? __builtin_bswap32(words[i + 2] ^ FONT_KEY_SWAPPED) : words[i + 2] ^ FONT_KEY;
    return n * 4;
}

static const font *font_of(int type) {
    static font fonts[FONTS];
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    if (type < 0 || type >= FONTS) die("no shared font %d", type);
    font *f = &fonts[type];
    pthread_mutex_lock(&lock);
    if (!f->data) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s.bfttf", dm_cfg()->sysfont, k_font[type]);
        *f = read_font(path);
        f->size = font_decrypt((uint32_t *)f->data, f->size);
        if (!f->size) die("%s is not a font of the console", path);
    }
    pthread_mutex_unlock(&lock);
    return f;
}
HLE_FORCE("_ZN2nn2pl22GetSharedFontLoadStateENS0_14SharedFontTypeE", "loaded", int, font_state, int type) { font_of(type); return 1; }
HLE_FORCE("_ZN2nn2pl20GetSharedFontAddressENS0_14SharedFontTypeE", "the font's bytes", const void *, font_address, int type) { return font_of(type)->data; }
HLE_FORCE("_ZN2nn2pl17GetSharedFontSizeENS0_14SharedFontTypeE", "its size", size_t, font_size, int type) { return font_of(type)->size; }
