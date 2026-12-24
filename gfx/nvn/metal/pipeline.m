// Render pipelines and depth-stencil states for the replay's state. A pipeline takes tens of milliseconds to compile the first time, so every one a
// run used is written down, and the next run makes them all on a background thread while the game starts
#include "mtl.h"
#include "../../../host/config.h"
#include "../dmsh_chain.h"
#include <unistd.h>

typedef struct {   // everything a pipeline depends on; unused parts zero. A record of the list on disk
    uint64_t vertex, pixel;
    uint16_t color[8], depth, stencil; uint32_t samples, channels; uint8_t blend_on, alpha_to_coverage, pad[2];
    blend_st blend[8]; va_st attr[16]; vs_st stream[16];
} pipeline_key;
enum { ZERO_STREAM = 30, STREAM_0 = 16 };   // vertex buffer indices: the constant zeros for inputs the game does not feed; its streams

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static NSMutableDictionary<NSData *, id> *g_made;   // NSNull: refused

static MTLVertexFormat vertex_format(int f) {
    #define ROW(first, a, b, c, d) case first: return MTLVertexFormat##a; case first + 12: return MTLVertexFormat##b; case first + 24: return MTLVertexFormat##c; case first + 36: return MTLVertexFormat##d
    switch (f) {   // four sizes of twelve kinds
    ROW(0x01, UCharNormalized, UChar2Normalized, UChar3Normalized, UChar4Normalized);
    ROW(0x02, CharNormalized, Char2Normalized, Char3Normalized, Char4Normalized);
    ROW(0x03, UChar, UChar2, UChar3, UChar4); ROW(0x04, Char, Char2, Char3, Char4); ROW(0x05, Half, Half2, Half3, Half4);
    ROW(0x06, UShortNormalized, UShort2Normalized, UShort3Normalized, UShort4Normalized);
    ROW(0x07, ShortNormalized, Short2Normalized, Short3Normalized, Short4Normalized);
    ROW(0x08, UShort, UShort2, UShort3, UShort4); ROW(0x09, Short, Short2, Short3, Short4); ROW(0x0A, Float, Float2, Float3, Float4);
    ROW(0x0B, UInt, UInt2, UInt3, UInt4); ROW(0x0C, Int, Int2, Int3, Int4);
    case NVN_FORMAT_RGB10A2: return MTLVertexFormatUInt1010102Normalized;
    case NVN_FORMAT_R11G11B10F: return MTLVertexFormatFloatRG11B10;
    case NVN_FORMAT_BGRA8: return MTLVertexFormatUChar4Normalized_BGRA;
    default: return MTLVertexFormatInvalid;
    }
    #undef ROW
}
typedef enum { NUMBER_FLOAT, NUMBER_UNSIGNED, NUMBER_SIGNED } number_kind;
static number_kind kind_of(int f) {   // what the shader finds in the register
    if (f < 0x01 || f > 0x30) return NUMBER_FLOAT;
    switch ((f - 1) % 12 + 1) { case 0x03: case 0x08: case 0x0B: return NUMBER_UNSIGNED; case 0x04: case 0x09: case 0x0C: return NUMBER_SIGNED; default: return NUMBER_FLOAT; }
}

static MTLBlendFactor factor(int f) {
    switch ((NVNblendFunc)f) {
    case NVN_BLEND_FUNC_ZERO: return MTLBlendFactorZero;
    case NVN_BLEND_FUNC_ONE: return MTLBlendFactorOne;
    case NVN_BLEND_FUNC_SRC_COLOR: return MTLBlendFactorSourceColor;
    case NVN_BLEND_FUNC_ONE_MINUS_SRC_COLOR: return MTLBlendFactorOneMinusSourceColor;
    case NVN_BLEND_FUNC_SRC_ALPHA: return MTLBlendFactorSourceAlpha;
    case NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA: return MTLBlendFactorOneMinusSourceAlpha;
    case NVN_BLEND_FUNC_DST_ALPHA: return MTLBlendFactorDestinationAlpha;
    case NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA: return MTLBlendFactorOneMinusDestinationAlpha;
    case NVN_BLEND_FUNC_DST_COLOR: return MTLBlendFactorDestinationColor;
    case NVN_BLEND_FUNC_ONE_MINUS_DST_COLOR: return MTLBlendFactorOneMinusDestinationColor;
    case NVN_BLEND_FUNC_SRC_ALPHA_SATURATE: return MTLBlendFactorSourceAlphaSaturated;
    case NVN_BLEND_FUNC_SRC1_COLOR: return MTLBlendFactorSource1Color;
    case NVN_BLEND_FUNC_ONE_MINUS_SRC1_COLOR: return MTLBlendFactorOneMinusSource1Color;
    case NVN_BLEND_FUNC_SRC1_ALPHA: return MTLBlendFactorSource1Alpha;
    case NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA: return MTLBlendFactorOneMinusSource1Alpha;
    case NVN_BLEND_FUNC_CONSTANT_COLOR: case NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_COLOR: case NVN_BLEND_FUNC_CONSTANT_ALPHA: case NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_ALPHA:
    case NVN_BLEND_FUNC_LARGE: break;   // the game cannot set a blend constant
    }
    return MTLBlendFactorOne;
}
// NVN's values from 1, in Metal's order
_Static_assert(NVN_BLEND_EQUATION_MAX - 1 == (int)MTLBlendOperationMax && NVN_STENCIL_OP_DECR_WRAP - 1 == (int)MTLStencilOperationDecrementWrap, "enum order");
_Static_assert(NVN_DEPTH_FUNC_ALWAYS - 1 == (int)MTLCompareFunctionAlways && NVN_STENCIL_FUNC_ALWAYS - 1 == (int)MTLCompareFunctionAlways, "enum order");
static MTLBlendOperation operation(int e) { return e ? (MTLBlendOperation)(e - 1) : MTLBlendOperationAdd; }

static pipeline_key key_now(const pass_formats *f, const Shader *vs, const Shader *ps) {   // from S, without what the shaders and targets ignore
    pipeline_key k; memset(&k, 0, sizeof k);
    k.vertex = S.shader[STAGE_VERTEX]; k.pixel = S.shader[STAGE_PIXEL]; k.depth = (uint16_t)f->depth; k.stencil = (uint16_t)f->stencil; k.samples = f->samples;
    k.alpha_to_coverage = (uint8_t)S.ms.a2c;
    for (int i = 0; i < 8; i++) {
        // a target the shader does not write keeps its contents
        k.color[i] = (uint16_t)f->color[i]; if (!f->color[i] || !ps || !(ps->colors >> i & 1)) continue;
        k.channels |= S.chmask.mask & 0xfu << 4 * i;
        if (S.color.blend_en >> i & 1) { k.blend_on |= (uint8_t)(1 << i); k.blend[i] = S.blend[i]; }
    }
    for (int i = 0; i < S.nattr && i < 16; i++) if (vs->inputs >> i & 1) { k.attr[i] = S.attr[i]; k.stream[S.attr[i].stream & 15] = S.stream[S.attr[i].stream & 15]; }
    return k;
}

// NVN converts nothing: an integer attribute read as float keeps its bits. The shader's `int_entry` takes those locations as integers (function
// constants 128 + location: unsigned, 144 + location: signed)
static id<MTLFunction> with_int_inputs(const Shader *vs, uint32_t as_unsigned, uint32_t as_signed) {
    MTLFunctionConstantValues *v = [MTLFunctionConstantValues new]; const bool yes = true; NSError *e = nil;
    for (NSUInteger i = 0; i < 16; i++) {
        if (as_unsigned >> i & 1) [v setConstantValue:&yes type:MTLDataTypeBool atIndex:128 + i];
        if (as_signed >> i & 1) [v setConstantValue:&yes type:MTLDataTypeBool atIndex:144 + i];
    }
    id<MTLFunction> fn = [vs->lib newFunctionWithName:vs->int_entry constantValues:v error:&e];
    if (!fn) LOG("[red] [nvn] vertex shader %s with integer inputs: %s", vs->key.UTF8String, e.localizedDescription.UTF8String);
    return fn ?: vs->fn;
}
static void set_vertex_inputs(MTLRenderPipelineDescriptor *d, const pipeline_key *k, const Shader *vs) {
    MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor]; uint32_t as_unsigned = 0, as_signed = 0;
    for (NSUInteger i = 0; i < 16; i++) {
        if (!(vs->inputs >> i & 1)) continue;
        MTLVertexFormat f = vertex_format(k->attr[i].fmt);
        if (f == MTLVertexFormatInvalid) {
            if (k->attr[i].fmt) RED_ONCE("vertex format %#x is not modelled: zeros", k->attr[i].fmt);
            v.attributes[i].format = MTLVertexFormatFloat4; v.attributes[i].bufferIndex = ZERO_STREAM;
            v.layouts[ZERO_STREAM].stride = 16; v.layouts[ZERO_STREAM].stepFunction = MTLVertexStepFunctionConstant; v.layouts[ZERO_STREAM].stepRate = 0;
            continue;
        }
        const vs_st *s = &k->stream[k->attr[i].stream & 15]; NSUInteger at = STREAM_0 + (k->attr[i].stream & 15); number_kind kind = kind_of(k->attr[i].fmt);
        if (kind != NUMBER_FLOAT && !(vs->int_inputs >> i & 1)) RED_ONCE("vertex shader %s reads integer attribute %lu as float", vs->key.UTF8String, (unsigned long)i);
        else if (kind == NUMBER_UNSIGNED) as_unsigned |= 1u << i;
        else if (kind == NUMBER_SIGNED) as_signed |= 1u << i;
        v.attributes[i].format = f; v.attributes[i].offset = k->attr[i].offset; v.attributes[i].bufferIndex = at;
        v.layouts[at].stride = s->stride ?: 4; v.layouts[at].stepRate = !s->stride ? 0 : s->divisor ?: 1;
        v.layouts[at].stepFunction = !s->stride ? MTLVertexStepFunctionConstant : s->divisor ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex;
    }
    d.vertexDescriptor = v; d.vertexFunction = as_unsigned | as_signed ? with_int_inputs(vs, as_unsigned, as_signed) : vs->fn;
}
static id<MTLRenderPipelineState> make(const pipeline_key *k) {
    Shader *vs = shader_get(k->vertex), *ps = shader_get(k->pixel); if (!vs) return nil;
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new]; NSError *e = nil;
    d.fragmentFunction = ps ? ps->fn : nil; d.rasterSampleCount = MAX(k->samples, 1u); d.alphaToCoverageEnabled = k->alpha_to_coverage;
    d.depthAttachmentPixelFormat = (MTLPixelFormat)k->depth; d.stencilAttachmentPixelFormat = (MTLPixelFormat)k->stencil;
    set_vertex_inputs(d, k, vs);
    for (NSUInteger i = 0; i < 8; i++) {
        MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[i]; uint32_t rgba = k->channels >> 4 * i & 0xf; const blend_st *b = &k->blend[i];
        c.pixelFormat = (MTLPixelFormat)k->color[i]; if (!k->color[i]) continue;
        c.writeMask = (rgba & 1 ? MTLColorWriteMaskRed : 0) | (rgba & 2 ? MTLColorWriteMaskGreen : 0) | (rgba & 4 ? MTLColorWriteMaskBlue : 0) | (rgba & 8 ? MTLColorWriteMaskAlpha : 0);
        c.blendingEnabled = k->blend_on >> i & 1; if (!c.blendingEnabled) continue;
        c.sourceRGBBlendFactor = factor(b->src_rgb); c.destinationRGBBlendFactor = factor(b->dst_rgb); c.rgbBlendOperation = operation(b->eq_rgb);
        c.sourceAlphaBlendFactor = factor(b->src_a); c.destinationAlphaBlendFactor = factor(b->dst_a); c.alphaBlendOperation = operation(b->eq_a);
    }
    id<MTLRenderPipelineState> p = [g_dev newRenderPipelineStateWithDescriptor:d error:&e];
    if (!p) LOG("[red] [nvn] pipeline %s / %s: %s", vs->key.UTF8String, ps ? ps->key.UTF8String : "-", e.localizedDescription.UTF8String);
    return p;
}

// ---------- The list of earlier runs ----------
static NSString *list_path(void) {   // beside the save folder; another shader build or record size is another list
    return [[@(dm_cfg()->save) stringByDeletingLastPathComponent] stringByAppendingPathComponent:[NSString stringWithFormat:@"pipelines-%s-%zu.bin", DMSH_CHAIN, sizeof(pipeline_key)]];
}
static void remember(NSData *key) {
    static dispatch_queue_t writer; static dispatch_once_t once;
    dispatch_once(&once, ^{ writer = dispatch_queue_create("dm.pipelines", DISPATCH_QUEUE_SERIAL); });
    dispatch_async(writer, ^{ FILE *f = fopen(list_path().fileSystemRepresentation, "ab"); if (f) { fwrite(key.bytes, key.length, 1, f); fclose(f); } });
}
static id<MTLRenderPipelineState> lookup(NSData *key, bool *known) {
    pthread_mutex_lock(&g_mu); if (!g_made) g_made = [NSMutableDictionary dictionary]; id p = g_made[key]; pthread_mutex_unlock(&g_mu);
    *known = p != nil; return p == NSNull.null ? nil : p;
}
static void store(NSData *key, id<MTLRenderPipelineState> p) { pthread_mutex_lock(&g_mu); g_made[key] = p ?: (id)NSNull.null; pthread_mutex_unlock(&g_mu); }
void pipelines_warm(void) {
    NSData *list = [NSData dataWithContentsOfFile:list_path()]; const NSUInteger n = list.length / sizeof(pipeline_key);
    // a run ended while it wrote one
    if (list.length % sizeof(pipeline_key)) truncate(list_path().fileSystemRepresentation, (off_t)(n * sizeof(pipeline_key)));
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSUInteger made = 0;
        for (NSUInteger i = 0; i < n; i++) @autoreleasepool {
            NSData *key = [list subdataWithRange:NSMakeRange(i * sizeof(pipeline_key), sizeof(pipeline_key))]; bool known; lookup(key, &known);
            if (known) continue;
            pipeline_key k; memcpy(&k, key.bytes, sizeof k); id<MTLRenderPipelineState> p = make(&k); if (p) { store(key, p); made++; }
        }
        if (n) LOG("[nvn] %lu pipelines of earlier runs made ahead", (unsigned long)made);
    });
}

id<MTLRenderPipelineState> pipeline_get(const pass_formats *f) {
    Shader *vs = shader_get(S.shader[STAGE_VERTEX]), *ps = shader_get(S.shader[STAGE_PIXEL]); if (!vs) return nil;
    pipeline_key k = key_now(f, vs, ps); NSData *key = [NSData dataWithBytes:&k length:sizeof k]; bool known;
    id<MTLRenderPipelineState> p = lookup(key, &known); if (known) return p;
    p = make(&k); store(key, p); if (p) remember(key);
    return p;
}

// ---------- Depth and stencil ----------
static MTLStencilOperation stencil_op(int op) { return op ? (MTLStencilOperation)(op - 1) : MTLStencilOperationKeep; }
static MTLCompareFunction compare(int f) { return f ? (MTLCompareFunction)(f - 1) : MTLCompareFunctionAlways; }
static MTLStencilDescriptor *face(int func, int fail, int zfail, int pass, uint32_t read, uint32_t write) {
    MTLStencilDescriptor *d = [MTLStencilDescriptor new]; d.stencilCompareFunction = compare(func); d.readMask = read; d.writeMask = write;
    d.stencilFailureOperation = stencil_op(fail); d.depthFailureOperation = stencil_op(zfail); d.depthStencilPassOperation = stencil_op(pass); return d;
}
id<MTLDepthStencilState> depth_stencil_get(const pass_formats *f) {
    static NSMutableDictionary<NSData *, id<MTLDepthStencilState>> *made; if (!made) made = [NSMutableDictionary dictionary];
    struct { ds_st ds; uint32_t read[2], write[2]; bool depth, stencil; } k; memset(&k, 0, sizeof k);
    k.ds = S.ds; k.depth = f->depth != MTLPixelFormatInvalid; k.stencil = f->stencil != MTLPixelFormatInvalid;
    memcpy(k.read, S.stencil_read, sizeof k.read); memcpy(k.write, S.stencil_write, sizeof k.write);
    NSData *key = [NSData dataWithBytes:&k length:sizeof k]; id<MTLDepthStencilState> have = made[key]; if (have) return have;
    MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new]; const ds_st *s = &S.ds; bool test = k.depth && s->dt;
    d.depthCompareFunction = test ? compare(s->df) : MTLCompareFunctionAlways; d.depthWriteEnabled = test && s->dw;
    if (k.stencil && s->st) {
        d.frontFaceStencil = face(s->sf_f, s->fail_f, s->zfail_f, s->zpass_f, k.read[0], k.write[0]);
        d.backFaceStencil = face(s->sf_b, s->fail_b, s->zfail_b, s->zpass_b, k.read[1], k.write[1]);
    }
    return made[key] = [g_dev newDepthStencilStateWithDescriptor:d];
}
