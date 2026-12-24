// The game's shaders, from the bundle gfx/tools/dmsh_vk.py writes (its docstring has the format). A program's stages share one descriptor set: the
// bundle moved the pixel stage's bindings past the vertex stage's.
#include "vk.h"
#include "../nvn_hmap.h"
#include "../../../host/config.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct __attribute__((packed)) { uint64_t key; uint32_t stage, spv_at, spv_len, refl_at, refl_len; } entry;
typedef struct __attribute__((packed)) { char magic[4]; uint32_t version, count; entry e[]; } bundle;
typedef struct __attribute__((packed)) { uint16_t binds, ins, outs, c1_len, local[3], pad; } refl_head;
typedef struct __attribute__((packed)) { uint8_t kind, type; uint16_t binding, count; int16_t reg, sampler; uint8_t written, ty; uint16_t dim; } refl_bind;
typedef struct { uint8_t loc, type; } refl_loc;

static const bundle *bundle_map(void) {
    const char *path = dm_cfg()->shaders;
    struct stat st;
    int fd = path ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    const bundle *b = fd >= 0 && !fstat(fd, &st) && (size_t)st.st_size > sizeof *b ? mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    if (fd >= 0) close(fd);
    if (b == MAP_FAILED || memcmp(b->magic, "DMVK", 4) || b->version != 1) VDIE("%s is no shader bundle", path ? path : "(DM_VK_SHADERS)");
    VLOG("%u shaders in %s", b->count, path);
    return b;
}
static const entry *find(const bundle *b, uint64_t key) {   // (sorted by key)
    uint32_t lo = 0, hi = b->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (b->e[mid].key < key) lo = mid + 1; else hi = mid;
    }
    return lo < b->count && b->e[lo].key == key ? &b->e[lo] : NULL;
}
static int slots_of(vk_kind kind) {   // the NVN slots a binding of this kind may name; -1: a kind that is not modelled
    switch (kind) {
    case VK_K_CBUF: case VK_K_SBUF: return 16;
    case VK_K_TEX: return 128;
    case VK_K_IMG: case VK_K_TEXI: return 32;
    case VK_K_SUPPORT: case VK_K_C1: case VK_K_C2: return 0;
    }
    return -1;
}
static bool parse(const uint8_t *p, vk_sh *s) {
    const refl_head *h = (const refl_head *)p;
    const refl_bind *b = (const refl_bind *)(h + 1);
    const refl_loc *loc = (const refl_loc *)(b + h->binds);
    if (h->binds > VK_SH_MAXB || h->ins > sizeof s->in) return false;
    for (int i = 0; i < h->binds; i++) {
        int slots = slots_of((vk_kind)b[i].kind);
        bool image = slots > 16;
        if (slots < 0 || (slots && (b[i].reg < 0 || b[i].reg >= slots)) || b[i].sampler >= 128 || (image && b[i].dim > VK_DIM_3D)) return false;
        s->b[s->nb++] = (vk_bind){(vk_kind)b[i].kind, (VkDescriptorType)b[i].type, b[i].binding, b[i].reg, b[i].sampler, (vk_dim)b[i].dim, b[i].written};
    }
    for (int i = 0; i < h->ins; i++) s->in[s->nin++] = loc[i].loc;
    for (int i = 0; i < h->outs; i++) s->outs |= 1u << loc[h->ins + i].loc;
    s->c1 = (const uint8_t *)(loc + h->ins + h->outs);
    s->c1_len = h->c1_len;
    return true;
}
const vk_sh *vk_shader(uint64_t key) {
    static const bundle *b;
    static nvn_hmap known = {.klen = sizeof key};
    if (!b) b = bundle_map();
    vk_sh *s = nvn_hm_get(&known, &key);
    if (s) return s->mod ? s : NULL;
    if (!(s = calloc(1, sizeof *s))) VDIE("no memory");
    nvn_hm_put(&known, &key, s);
    uint64_t name = __builtin_bswap64(key);   // the bundle's keys: the hash's first 16 hex digits as a number
    const entry *e = find(b, name);
    if (!e || !parse((const uint8_t *)b + e->refl_at, s)) {
        VLOG("[red] shader %016llx is %s: its draws are left out", (unsigned long long)name, e ? "not understood" : "not in the bundle");
        return NULL;
    }
    s->stage = (int)e->stage;
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = e->spv_len, .pCode = (const uint32_t *)((const uint8_t *)b + e->spv_at)};
    VK(vkCreateShaderModule(V.dev, &ci, NULL, &s->mod));
    return s;
}
