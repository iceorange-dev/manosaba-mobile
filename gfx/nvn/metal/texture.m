// The game's textures. One Metal texture per storage: texture objects over the same memory, format and shape are the same picture, whichever object
// drew it. A texture no pass or copy has written holds what the CPU put into its memory, block linear.
#include "mtl.h"
#include "../../tex/nvn_bcdec.h"
#include "../../tex/nvn_fmt_mtl.h"

// serial: without memory
typedef struct { const void *mem; uint64_t serial; int target, format, samples; uint32_t width, height, depth, levels; } storage_key;

@interface Texture : NSObject {
@public
    id<MTLTexture> mtl;
    int live; uint64_t drop_at;            // texture objects on it; the submission from which it can go once there are none
    bool cpu_filled, drawn;                // its memory can hold a picture; the GPU has written it since
    bool stale; uint64_t checked, hash;    // the CPU says it wrote; the submission its memory was last looked at, and what was seen
}
@end
@implementation Texture @end

@interface Descriptor : NSObject { @public tex_t t; view_t v; bool has_view; id<MTLTexture> view, of; MTLTextureType type; } @end
@implementation Descriptor @end
@interface Sampler : NSObject { @public samp_par p; id<MTLSamplerState> state; } @end
@implementation Sampler @end

enum { KEEP_SUBMISSIONS = 16 };   // commands recorded before a texture was finalized may still be submitted after it
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   // guards the three tables and the entries' live, drop_at and stale
static NSMutableDictionary<NSData *, Texture *> *g_textures;
static NSMutableDictionary<NSNumber *, Descriptor *> *g_descriptors;
static NSMutableDictionary<NSNumber *, Sampler *> *g_samplers;
__attribute__((constructor)) static void init(void) {
    g_textures = [NSMutableDictionary dictionary]; g_descriptors = [NSMutableDictionary dictionary]; g_samplers = [NSMutableDictionary dictionary];
}

static NSData *key_of(const tex_t *t) {
    storage_key k; memset(&k, 0, sizeof k);
    k.mem = t->mem; k.serial = t->mem ? 0 : t->serial; k.target = t->d.target; k.format = t->d.format; k.samples = t->d.samples;
    k.width = t->d.width; k.height = t->d.height; k.depth = t->d.depth; k.levels = t->d.levels;
    return [NSData dataWithBytes:&k length:sizeof k];
}
static Texture *entry(const tex_t *t) {   // g_mu held
    NSData *k = key_of(t); Texture *e = g_textures[k];
    if (e) return e;
    e = [Texture new]; e->drop_at = sub_number() + KEEP_SUBMISSIONS;
    const int gpu_only = NVN_TEXTURE_FLAGS_COMPRESSIBLE | NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET;
    e->cpu_filled = t->mem && (t->has_layout || (t->pool && !(t->pool->flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) && !(t->d.flags & gpu_only)));
    g_textures[k] = e; return e;
}
static Texture *locked_entry(const tex_t *t) { pthread_mutex_lock(&g_mu); Texture *e = entry(t); pthread_mutex_unlock(&g_mu); return e; }

void mtl_tex_live(const tex_t *t) { @autoreleasepool {
    pthread_mutex_lock(&g_mu); Texture *e = entry(t); if (!e->live++) { e->stale = true; e->drawn = false; } pthread_mutex_unlock(&g_mu);
} }
void mtl_tex_release(const tex_t *t) { @autoreleasepool {
    if (!t->serial) return;
    pthread_mutex_lock(&g_mu); Texture *e = entry(t); if (e->live > 0) e->live--; e->drop_at = sub_number() + KEEP_SUBMISSIONS; pthread_mutex_unlock(&g_mu);
} }
void mtl_tex_written(const tex_t *t) { @autoreleasepool { pthread_mutex_lock(&g_mu); entry(t)->stale = true; pthread_mutex_unlock(&g_mu); } }
static void let_go(Texture *e) {   // g_mu held: also of the views that descriptors still have of it, which would keep its memory
    for (Descriptor *d in g_descriptors.objectEnumerator) if (d->of && d->of == e->mtl) { retire(d->view); d->view = nil; d->of = nil; }
    retire(e->mtl); e->mtl = nil;
}
void textures_tick(void) {
    if (sub_number() % KEEP_SUBMISSIONS) return;
    pthread_mutex_lock(&g_mu);
    for (NSData *k in g_textures.allKeys) { Texture *e = g_textures[k]; if (!e->live && e->drop_at <= sub_number()) { let_go(e); [g_textures removeObjectForKey:k]; } }
    pthread_mutex_unlock(&g_mu);
}

// ---------- Making them ----------
static MTLPixelFormat metal_format(int nvn, uint8_t swizzle[4]) {
    uint32_t f = 0, unpacked; int bytes;
    if (!nvn_fmt_to_mtl(nvn, &f, swizzle)) return MTLPixelFormatInvalid;
    if (!g_dev.supportsBCTextureCompression && nvn_bc_unpacked((uint32_t)nvn, &unpacked, &bytes)) f = unpacked;   // upload.m decodes it
    return (MTLPixelFormat)f;
}
static bool is_depth(MTLPixelFormat f) {
    return f == MTLPixelFormatDepth16Unorm || f == MTLPixelFormatDepth32Float || f == MTLPixelFormatDepth32Float_Stencil8 || f == MTLPixelFormatStencil8;
}
static MTLTextureDescriptor *describe(const tex_t *t) {
    uint8_t swizzle[4]; MTLPixelFormat f = metal_format(t->d.format, swizzle); const char *bad = f ? nvn_texdesc_metal_check(&t->d) : "no Metal format";
    if (bad) { RED_ONCE("texture not made (%s): format %#x target %d %ux%ux%u", bad, t->d.format, t->d.target, t->d.width, t->d.height, t->d.depth); return nil; }
    MTLTextureDescriptor *d = [MTLTextureDescriptor new];
    d.pixelFormat = f; d.width = MAX(t->d.width, 1u); d.height = MAX(t->d.height, 1u); d.mipmapLevelCount = MAX(t->d.levels, 1u);
    d.storageMode = MTLStorageModePrivate; d.usage = MTLTextureUsageShaderRead;
    int bw, bh; nvn_fmt_bpb(t->d.format, &bw, &bh);
    if (!t->has_layout && bw == 1) d.usage |= MTLTextureUsageRenderTarget;
    if (t->d.flags & NVN_TEXTURE_FLAGS_IMAGE) d.usage |= MTLTextureUsageShaderWrite;
    switch ((NVNtextureTarget)t->d.target) {
    case NVN_TEXTURE_TARGET_1D: d.height = 1; break;
    case NVN_TEXTURE_TARGET_2D: case NVN_TEXTURE_TARGET_RECTANGLE: break;
    case NVN_TEXTURE_TARGET_3D: d.textureType = MTLTextureType3D; d.depth = t->d.depth; break;
    case NVN_TEXTURE_TARGET_1D_ARRAY: d.textureType = MTLTextureType2DArray; d.arrayLength = t->d.height; d.height = 1; break;
    case NVN_TEXTURE_TARGET_2D_ARRAY: d.textureType = MTLTextureType2DArray; d.arrayLength = t->d.depth; break;
    case NVN_TEXTURE_TARGET_2D_MULTISAMPLE: d.textureType = MTLTextureType2DMultisample; d.sampleCount = (NSUInteger)t->d.samples; d.mipmapLevelCount = 1; break;
    case NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY:
        d.textureType = MTLTextureType2DMultisampleArray; d.sampleCount = (NSUInteger)t->d.samples; d.arrayLength = t->d.depth; d.mipmapLevelCount = 1; break;
    case NVN_TEXTURE_TARGET_CUBEMAP: d.textureType = MTLTextureTypeCube; break;
    case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY: d.textureType = MTLTextureTypeCubeArray; d.arrayLength = MAX(t->d.depth / 6, 1u); break;
    case NVN_TEXTURE_TARGET_BUFFER: case NVN_TEXTURE_TARGET_LARGE: RED_ONCE("buffer textures are not modelled"); return nil;
    }
    return d;
}
static id<MTLTexture> make(const tex_t *t, bool memoryless) {
    MTLTextureDescriptor *d = describe(t); if (!d) return nil;
    if (memoryless) { d.storageMode = MTLStorageModeMemoryless; d.usage = MTLTextureUsageRenderTarget; }
    id<MTLTexture> mtl = [g_dev newTextureWithDescriptor:d];
    if (!mtl) RED_ONCE("no Metal texture of %ux%u, format %#x", t->d.width, t->d.height, t->d.format);
    return mtl;
}

// The game streams new pictures into a texture's memory without a call that says so. Its whole storage changes then, so 256 samples spread over it
// show it (hashing all of it would cost milliseconds a frame)
static uint64_t sample_storage(const tex_t *t) {
    enum { SAMPLES = 256, WORDS = 8 };
    uint64_t h = 0xcbf29ce484222325ull; size_t step = MAX(t->size / SAMPLES, (size_t)64) & ~(size_t)7;
    for (size_t at = 0; at + 64 <= t->size; at += step)
        for (int w = 0; w < WORDS; w++) { uint64_t v; memcpy(&v, t->mem + at + 8 * w, 8); h = (h ^ v) * 0x100000001b3ull; h ^= h >> 29; }
    return h;
}
static void refresh(Texture *e, const tex_t *t) {   // once a submission
    if (e->checked == sub_number() && e->mtl) return;
    e->checked = sub_number(); uint64_t h = sample_storage(t);
    pthread_mutex_lock(&g_mu); bool stale = e->stale; e->stale = false; pthread_mutex_unlock(&g_mu);
    if (e->mtl && !stale && h == e->hash) return;
    id<MTLTexture> next = make(t, false);   // draws already encoded keep the old picture
    if (next && upload_texture(next, t)) { retire(e->mtl); e->mtl = next; e->hash = h; }
}

id<MTLTexture> texture_of(const tex_t *t, tex_use use) {
    if (!t) return nil;
    Texture *e = locked_entry(t);
    bool memoryless = e->mtl.storageMode == MTLStorageModeMemoryless;
    switch (use) {
    case TEX_READ:
        if (e->cpu_filled && !e->drawn) { refresh(e, t); break; }
        if (memoryless) RED_ONCE("a depth target the game never read before is read: its contents were not kept (%ux%u)", t->d.width, t->d.height);
        if (!e->mtl || memoryless) e->mtl = make(t, false);
        break;
    case TEX_DRAW:
        if (memoryless) RED_ONCE("a depth target the game always cleared first is drawn over: its contents were not kept (%ux%u)", t->d.width, t->d.height);
        if (!e->mtl || memoryless) e->mtl = make(t, false);
        e->drawn = true; break;
    case TEX_DRAW_CLEARED: {   // depth cleared by every pass that uses it lives in tile memory only: 300 to 570 MB less in a trial
        uint8_t swizzle[4]; if (!e->mtl) e->mtl = make(t, is_depth(metal_format(t->d.format, swizzle)));
        e->drawn = true; break; }
    }
    return e->mtl;
}

// ---------- Views ----------
static MTLPixelFormat srgb_twin(MTLPixelFormat f) {   // the format that differs in sRGB decoding only; a view may use it without a usage flag
    switch ((int)f) {
    case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatBC1_RGBA: case MTLPixelFormatBC2_RGBA: case MTLPixelFormatBC3_RGBA:
    case MTLPixelFormatBC7_RGBAUnorm: return f + 1;
    case MTLPixelFormatRGBA8Unorm_sRGB: case MTLPixelFormatBGRA8Unorm_sRGB: case MTLPixelFormatBC1_RGBA_sRGB: case MTLPixelFormatBC2_RGBA_sRGB:
    case MTLPixelFormatBC3_RGBA_sRGB: case MTLPixelFormatBC7_RGBAUnorm_sRGB: return f - 1;
    default: break;
    }
    const NSUInteger astc = MTLPixelFormatASTC_4x4_LDR - MTLPixelFormatASTC_4x4_sRGB;
    if (f >= MTLPixelFormatASTC_4x4_sRGB && f <= MTLPixelFormatASTC_12x12_sRGB) return f + astc;
    if (f >= MTLPixelFormatASTC_4x4_LDR && f <= MTLPixelFormatASTC_12x12_LDR) return f - astc;
    return f;
}
MTLPixelFormat texture_view_format(const tex_t *t, const view_t *view, bool has_view) {
    uint8_t swizzle[4]; MTLPixelFormat own = metal_format(t->d.format, swizzle);
    if (!has_view || !view->set_format) return own;
    MTLPixelFormat f = metal_format(view->format, swizzle);
    if (f == own || f == srgb_twin(own)) return f;
    RED_ONCE("a view of format %#x on a texture of format %#x: the texture's is used", view->format, t->d.format); return own;
}

static void swizzle_of(const Descriptor *d, uint8_t out[4]) {
    uint8_t format[4], asked[4] = {NVN_SWZ_R, NVN_SWZ_G, NVN_SWZ_B, NVN_SWZ_A};
    metal_format(d->has_view && d->v.set_format ? d->v.format : d->t.d.format, format);
    if (d->has_view && d->v.set_swz) { asked[0] = d->v.swz_r; asked[1] = d->v.swz_g; asked[2] = d->v.swz_b; asked[3] = d->v.swz_a; }
    else if (d->t.d.swz_set) memcpy(asked, d->t.d.swz, 4);
    for (int i = 0; i < 4; i++) out[i] = asked[i] >= NVN_SWZ_R ? format[asked[i] - NVN_SWZ_R] : asked[i];
}

static id<MTLTexture> black(MTLTextureType type) {
    static __strong id<MTLTexture> made[16]; if (made[type]) return made[type];
    MTLTextureDescriptor *d = [MTLTextureDescriptor new]; d.textureType = type; d.pixelFormat = MTLPixelFormatRGBA8Unorm;
    bool multisample = type == MTLTextureType2DMultisample || type == MTLTextureType2DMultisampleArray;
    if (multisample) { d.sampleCount = 4; d.storageMode = MTLStorageModePrivate; } else d.storageMode = MTLStorageModeShared;
    id<MTLTexture> t = [g_dev newTextureWithDescriptor:d]; const uint32_t zero = 0;
    int faces = type == MTLTextureTypeCube || type == MTLTextureTypeCubeArray ? 6 : 1;
    for (int i = 0; i < faces && !multisample; i++) [t replaceRegion:MTLRegionMake3D(0, 0, 0, 1, 1, 1) mipmapLevel:0 slice:(NSUInteger)i withBytes:&zero bytesPerRow:4 bytesPerImage:4];
    return made[type] = t;
}

static id<MTLTexture> make_view(const Descriptor *d, id<MTLTexture> of, MTLTextureType type) {
    const view_t *v = &d->v; bool cube = type == MTLTextureTypeCube || type == MTLTextureTypeCubeArray, volume = of.textureType == MTLTextureType3D;
    bool of_cube = of.textureType == MTLTextureTypeCube || of.textureType == MTLTextureTypeCubeArray;
    NSUInteger all = volume ? 1 : of.arrayLength * (of_cube ? 6 : 1), first = d->has_view && v->set_layers ? v->min_layer : 0;
    NSUInteger count = d->has_view && v->set_layers && v->nlayers ? v->nlayers : all - MIN(first, all);
    if (type == MTLTextureType2D || type == MTLTextureType2DMultisample || type == MTLTextureType3D) count = 1;
    if (type == MTLTextureTypeCube) count = 6;
    NSUInteger level = d->has_view && v->set_levels ? v->base_level : 0;
    NSUInteger levels = d->has_view && v->set_levels && v->nlevels ? v->nlevels : of.mipmapLevelCount - MIN(level, of.mipmapLevelCount);
    bool fits = volume == (type == MTLTextureType3D) && count && first + count <= all && levels && level + levels <= of.mipmapLevelCount && (!cube || count % 6 == 0);
    if (!fits) {
        RED_ONCE("a texture of type %lu (%lu slices, %lu levels) bound where the shader reads type %lu, slices %lu+%lu, levels %lu+%lu: black", (unsigned long)of.textureType,
                 (unsigned long)all, (unsigned long)of.mipmapLevelCount, (unsigned long)type, (unsigned long)first, (unsigned long)count, (unsigned long)level, (unsigned long)levels);
        return nil;
    }
    uint8_t s[4]; swizzle_of(d, s); MTLPixelFormat f = texture_view_format(&d->t, v, d->has_view);
    const uint8_t identity[4] = {NVN_SWZ_R, NVN_SWZ_G, NVN_SWZ_B, NVN_SWZ_A};
    if (f == of.pixelFormat && type == of.textureType && count == all && levels == of.mipmapLevelCount && !memcmp(s, identity, 4)) return of;
    return [of newTextureViewWithPixelFormat:f textureType:type levels:NSMakeRange(level, levels) slices:NSMakeRange(first, count)
                                     swizzle:MTLTextureSwizzleChannelsMake(s[0], s[1], s[2], s[3])];   // (NVN's swizzle values are Metal's)
}

id<MTLTexture> texture_bound(int id_, MTLTextureType type) {
    pthread_mutex_lock(&g_mu); Descriptor *d = g_descriptors[@(id_)]; pthread_mutex_unlock(&g_mu);
    id<MTLTexture> of = d ? texture_of(&d->t, TEX_READ) : nil;
    if (!of) return black(type);
    if (d->of != of || d->type != type) { retire(d->view); d->view = make_view(d, of, type); d->of = of; d->type = type; }
    return d->view ?: black(type);
}
void mtl_reg_tex(int id_, const tex_t *t, const view_t *view) { @autoreleasepool {
    Descriptor *d = [Descriptor new]; if (t) d->t = *t; d->has_view = view; if (view) d->v = *view;
    pthread_mutex_lock(&g_mu); if (t) g_descriptors[@(id_)] = d; else [g_descriptors removeObjectForKey:@(id_)]; pthread_mutex_unlock(&g_mu);
} }

// ---------- Samplers ----------
static MTLSamplerAddressMode wrap(int mode) {
    switch ((NVNwrapMode)mode) {
    case NVN_WRAP_MODE_CLAMP: case NVN_WRAP_MODE_CLAMP_TO_EDGE: return MTLSamplerAddressModeClampToEdge;
    case NVN_WRAP_MODE_REPEAT: return MTLSamplerAddressModeRepeat;
    case NVN_WRAP_MODE_MIRROR_CLAMP: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_EDGE: return MTLSamplerAddressModeMirrorClampToEdge;
    // (the game cannot set a border colour)
    case NVN_WRAP_MODE_CLAMP_TO_BORDER: case NVN_WRAP_MODE_MIRROR_CLAMP_TO_BORDER: return MTLSamplerAddressModeClampToZero;
    case NVN_WRAP_MODE_MIRRORED_REPEAT: return MTLSamplerAddressModeMirrorRepeat;
    case NVN_WRAP_MODE_LARGE: break;
    }
    return MTLSamplerAddressModeRepeat;
}
static id<MTLSamplerState> make_sampler(const samp_par *p) {
    MTLSamplerDescriptor *d = [MTLSamplerDescriptor new]; NVNminFilter min = (NVNminFilter)p->minf;
    bool linear = min == NVN_MIN_FILTER_LINEAR || min == NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST || min == NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR;
    bool mip_nearest = min == NVN_MIN_FILTER_NEAREST_MIPMAP_NEAREST || min == NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST;
    d.minFilter = linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.magFilter = p->magf == NVN_MAG_FILTER_LINEAR ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.mipFilter = min <= NVN_MIN_FILTER_LINEAR ? MTLSamplerMipFilterNotMipmapped : mip_nearest ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
    d.sAddressMode = wrap(p->ws); d.tAddressMode = wrap(p->wt); d.rAddressMode = wrap(p->wr);
    d.maxAnisotropy = (NSUInteger)MIN(MAX(p->aniso, 1.f), 16.f);
    if (p->cmp_mode) d.compareFunction = (MTLCompareFunction)(p->cmp_func - 1);
    if (p->lod_bias != 0) { if (@available(macOS 26.0, iOS 26.0, *)) d.lodBias = MIN(MAX(p->lod_bias, -16.f), 15.999f); else RED_ONCE("sampler LOD bias needs iOS 26: left out"); }
    d.supportArgumentBuffers = YES;
    return [g_dev newSamplerStateWithDescriptor:d];
}
void mtl_reg_samp(int id_, const samp_par *p) { @autoreleasepool {
    Sampler *s = [Sampler new]; s->p = *p; pthread_mutex_lock(&g_mu); g_samplers[@(id_)] = s; pthread_mutex_unlock(&g_mu);
} }
id<MTLSamplerState> sampler_bound(int id_) {
    static Sampler *plain; if (!plain) plain = [Sampler new];
    pthread_mutex_lock(&g_mu); Sampler *s = g_samplers[@(id_)] ?: plain; pthread_mutex_unlock(&g_mu);
    if (!s->state) s->state = make_sampler(&s->p);
    return s->state;
}
