// Textures filled from their storage, ahead of the submission that samples them, and the copies between buffers and textures
#include "mtl.h"
#include "../../tex/nvn_bcdec.h"
#include "../../tex/nvn_deswizzle.h"
#include <unistd.h>

enum { BATCH = 64 << 20, BATCHES = 2 };   // staging memory of an upload command buffer, and how many may be on the GPU
static id<MTLCommandBuffer> g_cb;
static size_t g_bytes;
static dispatch_semaphore_t g_room;
static id<MTLComputePipelineState> g_deswizzle;

typedef struct { uint64_t src_off, dst_off, base, pitch; uint32_t row_bytes, rows, slices, th, td; } deswizzle_params;
static NSString *const k_deswizzle = @"#include <metal_stdlib>\n"
"using namespace metal;\n"
"struct P { ulong src_off, dst_off, base, pitch; uint row_bytes, rows, slices, th, td; };\n"
"// One thread moves 16 bytes: 32 of them a GOB (64 bytes x 8 rows), GOBs stacked 2^th high and 2^td deep in a block\n"
"kernel void deswizzle(device const uchar *src [[buffer(0)]], device uchar *dst [[buffer(1)]], constant P &p [[buffer(2)]], uint3 id [[thread_position_in_grid]]) {\n"
"  uint high = 1u << p.th, deep = 1u << p.td, across = (p.row_bytes + 63) >> 6, blocks = (p.rows + 8 * high - 1) >> (3 + p.th);\n"
"  uint in_gob = id.x & 31, gx = id.x >> 5, gy = id.y, z = id.z;\n"
"  uint x = (gx << 6) | ((((in_gob >> 4) << 1) | ((in_gob >> 1) & 1)) << 4), y = (gy << 3) | (((in_gob >> 2) & 3) << 1) | (in_gob & 1);\n"
"  if (x >= p.row_bytes || y >= p.rows || z >= p.slices) return;\n"
"  ulong block = 512ul * high * deep, gob = ((ulong)(z & (deep - 1)) << p.th) + (gy & (high - 1));\n"
"  ulong from = p.src_off + p.base + ((ulong)(z >> p.td) * across * blocks + (gy >> p.th) * across + gx) * block + gob * 512 + in_gob * 16;\n"
"  ulong to = p.dst_off + ((ulong)z * p.rows + y) * p.pitch + x; uint n = min(16u, p.row_bytes - x);\n"
"  if (n == 16 && ((from | to) & 15) == 0) *(device uint4 *)(dst + to) = *(device const uint4 *)(src + from);\n"
"  else for (uint i = 0; i < n; i++) dst[to + i] = src[from + i];\n"
"}\n";

static void init(void) {
    static dispatch_once_t once; dispatch_once(&once, ^{
        NSError *e = nil; id<MTLLibrary> lib = [g_dev newLibraryWithSource:k_deswizzle options:nil error:&e];
        g_deswizzle = lib ? [g_dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"deswizzle"] error:&e] : nil;
        if (!g_deswizzle) die("the texture upload kernel: %s", e.localizedDescription.UTF8String);
        g_room = dispatch_semaphore_create(BATCHES);
    });
}
static id<MTLCommandBuffer> commands(size_t bytes) {
    init();
    if (g_cb && g_bytes + bytes > BATCH) uploads_commit();
    if (!g_cb) { dispatch_semaphore_wait(g_room, DISPATCH_TIME_FOREVER); g_cb = [g_queue commandBuffer]; g_bytes = 0; }
    g_bytes += bytes; return g_cb;
}
void uploads_commit(void) {
    if (!g_cb) return;
    [g_cb addCompletedHandler:^(id<MTLCommandBuffer> cb) {
        if (cb.error) LOG("[red] [nvn] texture upload failed on the GPU: %s", cb.error.localizedDescription.UTF8String);
        dispatch_semaphore_signal(g_room);
    }];
    [g_cb commit]; g_cb = nil;
}

// One level of one layer as rows in the staging buffer
typedef struct { unsigned level, layer; uint32_t width, height, depth; size_t off, pitch, image; } piece;
static int layers_of(const tex_t *t) {
    switch (t->d.target) {
    case NVN_TEXTURE_TARGET_1D_ARRAY: return (int)t->d.height;
    case NVN_TEXTURE_TARGET_2D_ARRAY: case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY: return (int)t->d.depth;
    case NVN_TEXTURE_TARGET_CUBEMAP: return 6;
    default: return 1;
    }
}
static NSData *pieces_of(const tex_t *t, id<MTLTexture> to, int block_w, int block_h, size_t block_bytes, size_t *total) {
    NSMutableData *all = [NSMutableData data]; *total = 0;
    for (unsigned level = 0; level < to.mipmapLevelCount; level++) for (int layer = 0; layer < layers_of(t); layer++) {
        piece p = {.level = level, .layer = (unsigned)layer, .width = MAX((uint32_t)to.width >> level, 1u), .height = MAX((uint32_t)to.height >> level, 1u),
                   .depth = MAX((uint32_t)to.depth >> level, 1u), .off = *total};
        p.pitch = (p.width + (size_t)block_w - 1) / (size_t)block_w * block_bytes; p.image = p.pitch * ((p.height + (size_t)block_h - 1) / (size_t)block_h);
        *total += (p.image * p.depth + 255) & ~(size_t)255; [all appendBytes:&p length:sizeof p];
    }
    return all;
}
static void copy_pieces(id<MTLCommandBuffer> cb, id<MTLBuffer> staging, NSData *pieces, id<MTLTexture> to) {
    id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder]; const piece *p = pieces.bytes;
    for (size_t i = 0; i < pieces.length / sizeof *p; i++)
        [b copyFromBuffer:staging sourceOffset:p[i].off sourceBytesPerRow:p[i].pitch sourceBytesPerImage:p[i].image sourceSize:MTLSizeMake(p[i].width, p[i].height, p[i].depth)
                toTexture:to destinationSlice:p[i].layer destinationLevel:p[i].level destinationOrigin:MTLOriginMake(0, 0, 0)];
    [b endEncoding];
}

// A GPU without BC (before the A18 / M-series): the game has three small BC textures, decoded here
static bool upload_decoded(id<MTLTexture> to, const tex_t *t, int pixel) {
    int bw, bh; size_t total, block = (size_t)nvn_fmt_bpb(t->d.format, &bw, &bh); NSData *pieces = pieces_of(t, to, 1, 1, (size_t)pixel, &total);
    id<MTLBuffer> staging = [g_dev newBufferWithLength:total options:MTLResourceStorageModeShared]; const piece *p = pieces.bytes; bool ok = staging != nil;
    for (size_t i = 0; ok && i < pieces.length / sizeof *p; i++) {
        size_t pitch = (p[i].width + 3) / 4 * block, image = pitch * ((p[i].height + 3) / 4);
        NSMutableData *blocks = [NSMutableData dataWithLength:image * p[i].depth];
        ok = !nvn_deswizzle(&t->d, p[i].level, p[i].layer, t->mem, blocks.mutableBytes, pitch);
        for (uint32_t z = 0; ok && z < p[i].depth; z++)
            nvn_bc_decode((uint32_t)t->d.format, (const uint8_t *)blocks.bytes + z * image, pitch, p[i].width, p[i].height, (uint8_t *)staging.contents + p[i].off + z * p[i].image, p[i].pitch);
    }
    if (ok) copy_pieces(commands(total), staging, pieces, to);
    return ok;
}

bool upload_texture(id<MTLTexture> to, const tex_t *t) {
    uint32_t decoded; int pixel, bw, bh; size_t total, block = (size_t)nvn_fmt_bpb(t->d.format, &bw, &bh);
    if (!g_dev.supportsBCTextureCompression && nvn_bc_unpacked((uint32_t)t->d.format, &decoded, &pixel)) return upload_decoded(to, t, pixel);
    NSData *pieces = pieces_of(t, to, bw, bh, block, &total);
    id<MTLCommandBuffer> cb = commands(total);
    uintptr_t page = (uintptr_t)getpagesize(), lo = (uintptr_t)t->mem & ~(page - 1), hi = ((uintptr_t)t->mem + t->size + page - 1) & ~(page - 1);
    id<MTLBuffer> storage = [g_dev newBufferWithBytesNoCopy:(void *)lo length:hi - lo options:MTLResourceStorageModeShared deallocator:nil];
    id<MTLBuffer> staging = [g_dev newBufferWithLength:total options:MTLResourceStorageModePrivate];
    if (!storage || !staging) { RED_ONCE("no memory to upload a texture of %zu bytes", total); return false; }
    id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder]; bool ok = true; const piece *p = pieces.bytes;
    [c setComputePipelineState:g_deswizzle]; [c setBuffer:storage offset:0 atIndex:0]; [c setBuffer:staging offset:0 atIndex:1];
    for (size_t i = 0; ok && i < pieces.length / sizeof *p; i++) {
        deswizzle_params d = {.src_off = (uintptr_t)t->mem - lo, .dst_off = p[i].off, .pitch = p[i].pitch}; uint32_t bytes;
        ok = !nvn_deswizzle_geom(&t->d, p[i].level, p[i].layer, &d.row_bytes, &d.rows, &d.slices, &d.base, &d.th, &d.td, &bytes);
        [c setBytes:&d length:sizeof d atIndex:2];
        if (ok) [c dispatchThreadgroups:MTLSizeMake((d.row_bytes + 63) >> 6, (d.rows + 7) >> 3, d.slices) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
    }
    [c endEncoding];
    if (ok) copy_pieces(cb, staging, pieces, to); else RED_ONCE("the layout of a texture of format %#x, target %d is not modelled", t->d.format, t->d.target);
    return ok;
}

// ---------- Copies ----------
// slices: copied one by one (1 for a volume)
typedef struct { NSUInteger level, slice; MTLOrigin origin; MTLSize size; NSUInteger slices; bool volume; } place;
static place place_of(id<MTLTexture> m, const view_t *v, bool has_view, const NVNcopyRegion *r) {
    NSUInteger depth = r->depth ? (NSUInteger)r->depth : 1, layer = has_view && v->set_layers ? v->min_layer : 0;
    bool volume = m.textureType == MTLTextureType3D;
    return (place){.level = has_view && v->set_levels ? v->base_level : 0, .slice = volume ? 0 : layer + (NSUInteger)r->zoffset, .volume = volume, .slices = volume ? 1 : depth,
                   .origin = MTLOriginMake((NSUInteger)r->xoffset, (NSUInteger)r->yoffset, volume ? (NSUInteger)r->zoffset : 0),
                   .size = MTLSizeMake((NSUInteger)r->width, (NSUInteger)r->height, volume ? depth : 1)};
}
typedef struct { size_t row, image, all; } packed;   // the buffer's side: rows without gaps
static packed packed_size(const p_copy_b2t *c) {
    int bw, bh;
    size_t block = (size_t)nvn_fmt_bpb(c->tex->d.format, &bw, &bh), row = (size_t)((c->r.width + bw - 1) / bw) * block, image = row * (size_t)((c->r.height + bh - 1) / bh);
    return (packed){row, image, image * (size_t)MAX(c->r.depth, 1)};
}
void nvn_be_copy_b2t(const p_copy_b2t *c) {
    if (!c->tex) return;
    // (the rest of the texture as its memory has it)
    packed b = packed_size(c); NSUInteger off; id<MTLBuffer> from = memory_buffer(c->src, b.all, &off); texture_of(c->tex, TEX_READ);
    id<MTLTexture> to = texture_of(c->tex, TEX_DRAW); if (!from || !to) return;
    place p = place_of(to, &c->view, c->has_view, &c->r);
    for (NSUInteger z = 0; z < p.slices; z++)
        [sub_blit() copyFromBuffer:from sourceOffset:off + z * b.image sourceBytesPerRow:b.row sourceBytesPerImage:b.image sourceSize:p.size
                         toTexture:to destinationSlice:p.slice + z destinationLevel:p.level destinationOrigin:p.origin];
}
void nvn_be_copy_t2b(const p_copy_b2t *c) {
    if (!c->tex) return;
    packed b = packed_size(c); NSUInteger off; id<MTLBuffer> to = memory_buffer(c->src, b.all, &off); id<MTLTexture> from = texture_of(c->tex, TEX_READ);
    if (!from || !to) return;
    place p = place_of(from, &c->view, c->has_view, &c->r);
    for (NSUInteger z = 0; z < p.slices; z++)
        [sub_blit() copyFromTexture:from sourceSlice:p.slice + z sourceLevel:p.level sourceOrigin:p.origin sourceSize:p.size
                           toBuffer:to destinationOffset:off + z * b.image destinationBytesPerRow:b.row destinationBytesPerImage:b.image];
}
void nvn_be_copy_t2t(const p_copy_t2t *c) {
    if (!c->src || !c->dst) return;
    id<MTLTexture> from = texture_of(c->src, TEX_READ); texture_of(c->dst, TEX_READ); id<MTLTexture> to = texture_of(c->dst, TEX_DRAW);
    if (!from || !to || from.pixelFormat != to.pixelFormat || c->sr.width != c->dr.width || c->sr.height != c->dr.height) {
        RED_ONCE("a texture copy that converts or scales is not modelled (formats %#x, %#x)", c->src->d.format, c->dst->d.format); return; }
    place s = place_of(from, &c->sv, c->has_sv, &c->sr), d = place_of(to, &c->dv, c->has_dv, &c->dr);
    for (NSUInteger z = 0; z < MIN(s.slices, d.slices); z++)
        [sub_blit() copyFromTexture:from sourceSlice:s.slice + z sourceLevel:s.level sourceOrigin:s.origin sourceSize:s.size
                          toTexture:to destinationSlice:d.slice + z destinationLevel:d.level destinationOrigin:d.origin];
}
