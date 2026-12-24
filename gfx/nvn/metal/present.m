// What is shown and when. PresentTexture queues a frame; with a window the display link shows the frames in order, each for its present period; without
// one (tests) they are only counted. Pictures can be saved as PNG on the way
#include "mtl.h"
#import <QuartzCore/QuartzCore.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "../../../host/config.h"
#include "../../../host/front.h"
#include "../nvn_pace.h"
#include <TargetConditionals.h>
#if !TARGET_OS_SIMULATOR
#import <MetalFX/MetalFX.h>
#endif

enum { QUEUE = 8, TIMES = 64, LINK_SILENT_MS = 100 };
typedef struct { tex_t t; uint64_t period; int crop[4]; } frame_t;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   // guards the queue and the link's ticks
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static frame_t g_queue_[QUEUE];
static uint64_t g_in, g_out, g_done;                       // tickets queued, taken, no longer reading their texture
static uint64_t g_ticks, g_tick_ns;
static struct { uint64_t ticket; double at; } g_shown[TIMES];
static CAMetalDisplayLink *g_link;
static atomic_bool g_discard, g_upscale;
static atomic_int g_fps = 60, g_interval = 1;

int mtl_fps_target(void) { return atomic_load(&g_fps); }
void mtl_fps_set(int fps) { atomic_store(&g_fps, fps == 30 ? 30 : 60); }
void mtl_upscale_set(int on) { atomic_store(&g_upscale, on); }

// ---------- The picture on the screen's texture ----------
static id<MTLRenderPipelineState> present_pipeline(MTLPixelFormat f) {
    static id<MTLRenderPipelineState> p; static MTLPixelFormat made; if (p && made == f) return p;
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\nstruct V { float4 p [[position]]; float2 uv; };\n"
        "vertex V vs(uint i [[vertex_id]]) { float2 uv = float2((i << 1) & 2, i & 2); return {float4(uv * float2(2, -2) + float2(-1, 1), 0, 1), uv}; }\n"
        "fragment float4 fs(V in [[stage_in]], texture2d<float> t [[texture(0)]], constant float4 *crop [[buffer(0)]]) {\n"
        "  constexpr sampler s(filter::linear); return t.sample(s, clamp(in.uv * crop[0].zw + crop[0].xy, crop[1].xy, crop[1].zw)); }\n";
    NSError *e = nil; id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&e]; MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vs"]; d.fragmentFunction = [lib newFunctionWithName:@"fs"]; d.colorAttachments[0].pixelFormat = f;
    p = [g_dev newRenderPipelineStateWithDescriptor:d error:&e]; made = f; if (!p) die("the present pipeline: %s", e.localizedDescription.UTF8String);
    return p;
}
static id<MTLTexture> undecoded(id<MTLTexture> t) {   // the console scans an sRGB swapchain out as its bytes
    MTLPixelFormat f = t.pixelFormat == MTLPixelFormatRGBA8Unorm_sRGB ? MTLPixelFormatRGBA8Unorm : t.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB ? MTLPixelFormatBGRA8Unorm : t.pixelFormat;
    return f == t.pixelFormat ? t : [t newTextureViewWithPixelFormat:f];
}
static MTLViewport fit(double w, double h, double pw, double ph) {   // the picture's shape, centered
    double scale = MIN(w / pw, h / ph), vw = MIN(round(pw * scale), w), vh = MIN(round(ph * scale), h);
    if (fabs((w / h) / (pw / ph) - 1) < 0.01) { vw = w; vh = h; }
    return (MTLViewport){floor((w - vw) / 2), floor((h - vh) / 2), vw, vh, 0, 1};
}
#if TARGET_OS_SIMULATOR
static id<MTLTexture> upscaled(id<MTLCommandBuffer> cb, id<MTLTexture> src, const MTLRegion *r, MTLViewport vp) { (void)cb; (void)src; (void)r; (void)vp; return nil; }
#else
static id<MTLTexture> upscaled(id<MTLCommandBuffer> cb, id<MTLTexture> src, const MTLRegion *r, MTLViewport vp) {   // by MetalFX, at the size shown; nil: not
    static id<MTLFXSpatialScaler> scaler; static id<MTLTexture> out; NSUInteger w = (NSUInteger)vp.width, h = (NSUInteger)vp.height;
    bool useful = atomic_load(&g_upscale) && w > r->size.width && h > r->size.height && !r->origin.x && !r->origin.y && [MTLFXSpatialScalerDescriptor supportsDevice:g_dev];
    if (!useful) return nil;
    if (!scaler || scaler.inputWidth != src.width || scaler.inputHeight != src.height || scaler.outputWidth != w || scaler.outputHeight != h || scaler.colorTextureFormat != src.pixelFormat) {
        MTLFXSpatialScalerDescriptor *d = [MTLFXSpatialScalerDescriptor new]; d.inputWidth = src.width; d.inputHeight = src.height; d.outputWidth = w; d.outputHeight = h;
        d.colorTextureFormat = d.outputTextureFormat = src.pixelFormat; d.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;
        scaler = [d newSpatialScalerWithDevice:g_dev]; if (!scaler) { RED_ONCE("MetalFX makes no scaler for %lux%lu", (unsigned long)w, (unsigned long)h); return nil; }
        MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:src.pixelFormat width:w height:h mipmapped:NO];
        t.storageMode = MTLStorageModePrivate; t.usage = scaler.outputTextureUsage | MTLTextureUsageShaderRead; out = [g_dev newTextureWithDescriptor:t];
    }
    scaler.inputContentWidth = r->size.width; scaler.inputContentHeight = r->size.height; scaler.colorTexture = src; scaler.outputTexture = out;
    [scaler encodeToCommandBuffer:cb]; return out;
}
#endif
static MTLRegion picture_of(const frame_t *f, id<MTLTexture> t) {
    const int *c = f->crop; bool cropped = c[2] > 0 && c[3] > 0 && c[0] >= 0 && c[1] >= 0 && (NSUInteger)(c[0] + c[2]) <= t.width && (NSUInteger)(c[1] + c[3]) <= t.height;
    return cropped ? MTLRegionMake2D((NSUInteger)c[0], (NSUInteger)c[1], (NSUInteger)c[2], (NSUInteger)c[3]) : MTLRegionMake2D(0, 0, t.width, t.height);
}
static void encode_present(id<MTLCommandBuffer> cb, const frame_t *f, id<MTLTexture> game, id<MTLTexture> screen) {
    id<MTLTexture> src = undecoded(game); MTLRegion r = picture_of(f, src);
    MTLViewport vp = fit(screen.width, screen.height, r.size.width, r.size.height); id<MTLTexture> big = upscaled(cb, src, &r, vp);
    if (big) { src = big; r = MTLRegionMake2D(0, 0, big.width, big.height); }
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor renderPassDescriptor]; float w = src.width, h = src.height;
    d.colorAttachments[0].texture = screen; d.colorAttachments[0].loadAction = MTLLoadActionClear; d.colorAttachments[0].storeAction = MTLStoreActionStore;
    const float x = r.origin.x, y = r.origin.y, rw = r.size.width, rh = r.size.height;
    const float crop[8] = {x / w, y / h, rw / w, rh / h, (x + 0.5f) / w, (y + 0.5f) / h, (x + rw - 0.5f) / w, (y + rh - 0.5f) / h};   // sampled inside the picture only
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d]; [e setViewport:vp]; [e setRenderPipelineState:present_pipeline(screen.pixelFormat)];
    [e setFragmentTexture:src atIndex:0]; [e setFragmentBytes:crop length:sizeof crop atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding];
}

// ---------- Pictures as files: DM_NVN_SHOT=<frame>[,<frame>...]:<path with %d>, and the command channel's shot ----------
static struct { uint64_t frame; char path[1024]; } g_shots[64];
static int g_nshots;
static uint64_t g_presented;
void dm_gfx_shot_at(long k, const char *path) {
    pthread_mutex_lock(&g_mu);
    if (g_nshots < 64) { g_shots[g_nshots].frame = g_presented + (uint64_t)MAX(k, 1); strlcpy(g_shots[g_nshots].path, path, sizeof g_shots[0].path); g_nshots++; }
    pthread_mutex_unlock(&g_mu);
}
static void plan_shots(const char *spec) {
    const char *path = spec ? strchr(spec, ':') : NULL; if (!path) return;
    for (const char *p = spec; p && p < path && g_nshots < 64; p = strchr(p, ','), p = p ? p + 1 : NULL) {
        long at = strtol(p, NULL, 10); g_shots[g_nshots].frame = (uint64_t)at; snprintf(g_shots[g_nshots].path, sizeof g_shots[0].path, path + 1, (int)at); g_nshots++; }
}
static void write_png(id<MTLTexture> t, const char *path) {
    NSUInteger row = t.width * 4; id<MTLBuffer> out = [g_dev newBufferWithLength:row * t.height options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cb = [g_queue commandBuffer]; id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(t.width, t.height, 1) toBuffer:out destinationOffset:0
        destinationBytesPerRow:row destinationBytesPerImage:row * t.height];
    [b endEncoding]; [cb commit]; [cb waitUntilCompleted];
    bool bgra = t.pixelFormat == MTLPixelFormatBGRA8Unorm || t.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB; CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGBitmapInfo info = (CGBitmapInfo)kCGImageAlphaNoneSkipLast; if (bgra) info = (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little;
    CGContextRef c = CGBitmapContextCreate(out.contents, t.width, t.height, 8, row, space, info); CGImageRef image = c ? CGBitmapContextCreateImage(c) : NULL;
    CGImageDestinationRef file = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(path)], (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
    if (file && image) CGImageDestinationAddImage(file, image, NULL);
    bool ok = file && image && CGImageDestinationFinalize(file); LOG("%s[nvn] screenshot %s", ok ? "" : "[red] ", path);
    if (file) CFRelease(file); if (image) CGImageRelease(image); if (c) CGContextRelease(c); CGColorSpaceRelease(space);
}
static void take_shots(id<MTLTexture> t) {   // the frame that is about to be shown
    pthread_mutex_lock(&g_mu); uint64_t n = ++g_presented; char due[64][1024]; int k = 0;
    for (int i = 0; i < g_nshots;) if (g_shots[i].frame <= n) { strlcpy(due[k++], g_shots[i].path, sizeof due[0]); g_shots[i] = g_shots[--g_nshots]; } else i++;
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < k; i++) write_png(t, due[i]);
}

// ---------- The display link ----------
static void finish(uint64_t ticket, double shown) {   // its texture is free again; when it reached the screen: -1 never, 0 not known yet
    pthread_mutex_lock(&g_mu); g_done = MAX(g_done, ticket); g_shown[ticket % TIMES].ticket = ticket; g_shown[ticket % TIMES].at = shown; pthread_cond_broadcast(&g_cv); pthread_mutex_unlock(&g_mu);
}
@interface LinkDelegate : NSObject <CAMetalDisplayLinkDelegate> @end
@implementation LinkDelegate
- (void)metalDisplayLink:(CAMetalDisplayLink *)link needsUpdate:(CAMetalDisplayLinkUpdate *)update {
    static nvn_pacer pacer; frame_t f; uint64_t ticket = 0;
    float hz = mtl_fps_target(); if (link.preferredFrameRateRange.preferred != hz) link.preferredFrameRateRange = CAFrameRateRangeMake(hz, hz, hz);
    pthread_mutex_lock(&g_mu);
    g_ticks++; g_tick_ns = now_ns();
    if (g_out < g_in && nvn_fifo_due(&pacer, (uint64_t)(update.targetPresentationTimestamp * 1e9), g_queue_[g_out % QUEUE].period)) { f = g_queue_[g_out % QUEUE]; ticket = ++g_out; }
    pthread_cond_broadcast(&g_cv); pthread_mutex_unlock(&g_mu);
    if (!ticket) return;
    id<MTLTexture> game = texture_of(&f.t, TEX_READ); if (!game) { finish(ticket, -1); return; }
    take_shots(game);
    id<MTLCommandBuffer> cb = [g_queue commandBuffer]; encode_present(cb, &f, game, update.drawable.texture);
    [update.drawable addPresentedHandler:^(id<MTLDrawable> d) { finish(ticket, d.presentedTime > 0 ? d.presentedTime : -1); }];
    [cb addCompletedHandler:^(id<MTLCommandBuffer> c) { if (c.error) LOG("[red] [nvn] present: %s", c.error.localizedDescription.UTF8String); finish(ticket, 0); }];
    [cb presentDrawable:update.drawable]; [cb commit];
}
@end
static void *link_thread(void *layer) {
    pthread_setname_np("nvn-present"); pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    @autoreleasepool {
        LinkDelegate *delegate = [LinkDelegate new]; CAMetalDisplayLink *link = [[CAMetalDisplayLink alloc] initWithMetalLayer:(__bridge CAMetalLayer *)layer];
        link.delegate = delegate; [link addToRunLoop:NSRunLoop.currentRunLoop forMode:NSDefaultRunLoopMode]; g_link = link; CFRunLoopRun();
    }
    return NULL;
}
void present_init(void) { mtl_fps_set(dm_cfg()->fps); mtl_upscale_set(dm_cfg()->upscale); plan_shots(dm_cfg()->shots); }

// ---------- The game's side ----------
uint64_t mtl_present(const tex_t *t, double period_s, const int crop[4]) { @autoreleasepool {
    static bool started; void *layer = front_metal_layer();
    if (atomic_load(&g_discard)) return 0;
    if (layer && !started) { started = true; pthread_t th; if (pthread_create(&th, NULL, link_thread, layer)) die("the present thread"); pthread_detach(th); }
    pthread_mutex_lock(&g_mu);
    while (layer && g_in - g_done >= QUEUE) pthread_cond_wait(&g_cv, &g_mu);
    frame_t *f = &g_queue_[g_in % QUEUE]; *f = (frame_t){.t = *t, .period = (uint64_t)(period_s * 1e9)}; memcpy(f->crop, crop, sizeof f->crop); uint64_t ticket = ++g_in;
    if (!layer) g_out = ticket;
    pthread_mutex_unlock(&g_mu);
    if (!layer) { id<MTLTexture> game = texture_of(t, TEX_READ); if (game) take_shots(game); finish(ticket, 0); }
    return ticket;
} }
static void drop_queued(uint64_t up_to) {   // g_mu held: frames the link has not taken are never shown
    for (; g_out < up_to; g_done = MAX(g_done, g_out)) { g_out++; g_shown[g_out % TIMES].ticket = g_out; g_shown[g_out % TIMES].at = -1; }
    pthread_cond_broadcast(&g_cv);
}
void mtl_present_wait(uint64_t ticket) {
    pthread_mutex_lock(&g_mu);
    while (g_done < ticket) {
        const struct timespec silence = {0, LINK_SILENT_MS * 1000000l}; pthread_cond_timedwait_relative_np(&g_cv, &g_mu, &silence);
        if (g_out < ticket && now_ns() - g_tick_ns > LINK_SILENT_MS * 1000000ull) drop_queued(ticket);   // a hidden window's link does not tick: the game goes on
    }
    pthread_mutex_unlock(&g_mu);
}
void mtl_present_discard(int on) {
    atomic_store(&g_discard, on); if (!on) return;
    pthread_mutex_lock(&g_mu); drop_queued(g_in); while (g_done < g_in) pthread_cond_wait(&g_cv, &g_mu); pthread_mutex_unlock(&g_mu);
}
double mtl_presented_time(uint64_t ticket) {
    pthread_mutex_lock(&g_mu); double at = g_shown[ticket % TIMES].ticket == ticket ? g_shown[ticket % TIMES].at : 0; pthread_mutex_unlock(&g_mu); return at;
}
bool mtl_link_active(void) { return g_link != nil; }
void mtl_link_set_interval(int refreshes) { atomic_store(&g_interval, refreshes); }
bool mtl_link_wait_tick(uint64_t timeout_ns) {   // until the link has ticked for the time a frame stays on screen
    static uint64_t last; uint64_t ticks = (uint64_t)MAX(atomic_load(&g_interval) * mtl_fps_target() / 60, 1);
    const struct timespec limit = {(time_t)(timeout_ns / 1000000000ull), (long)(timeout_ns % 1000000000ull)}; bool in_time = true;
    pthread_mutex_lock(&g_mu); while (g_ticks < last + ticks && in_time) in_time = !pthread_cond_timedwait_relative_np(&g_cv, &g_mu, &limit);
    last = g_ticks; pthread_mutex_unlock(&g_mu); return in_time;
}
