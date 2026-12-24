// Submissions: the command buffer, its arena, what must outlive it, and what happens when it completes
#include "metal.h"
#include <mach/mach_time.h>

id<MTLDevice> g_dev;
id<MTLCommandQueue> g_queue;

@interface Chunk : NSObject { @public id<MTLBuffer> buf; size_t used; } @end
@implementation Chunk @end

enum { CHUNK = 1 << 20, FRAMES = 64 };
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   // guards everything below up to the frame times
static pthread_cond_t g_done_cv = PTHREAD_COND_INITIALIZER;
static uint64_t g_fence, g_done;
static NSMutableArray *g_garbage;
static NSMutableArray<Chunk *> *g_free_chunks;
static struct { uint64_t frame; int running; double ms; } g_time[FRAMES];
static uint64_t g_frame;

static struct {   // the submission being recorded (the submitting thread's)
    id<MTLCommandBuffer> cb; id<MTLBlitCommandEncoder> blit;
    NSMutableArray<Chunk *> *chunks; NSMutableArray<NSNumber *> *counters; uint64_t number;   // counters: where the game wants the time it completes
} g_sub;

static void device_init(void) {
    g_dev = MTLCreateSystemDefaultDevice();
    if (!g_dev || !g_dev.hasUnifiedMemory) die("a Metal device with unified memory is required (the game's memory pools are used in place)");
    g_queue = [g_dev newCommandQueue];
    g_garbage = [NSMutableArray array]; g_free_chunks = [NSMutableArray array];
    present_init(); pipelines_warm();
    LOG("[nvn] Metal device %s", g_dev.name.UTF8String);
}
__attribute__((constructor)) static void init(void) { @autoreleasepool { device_init(); } }

id<MTLCommandBuffer> sub_commands(void) { return g_sub.cb; }
uint64_t sub_number(void) { return g_sub.number; }

id<MTLBlitCommandEncoder> sub_blit(void) {
    if (!g_sub.blit) { pass_end(); g_sub.blit = [g_sub.cb blitCommandEncoder]; }
    return g_sub.blit;
}
void sub_blit_end(void) { [g_sub.blit endEncoding]; g_sub.blit = nil; }

void retire(id object) {
    if (!object) return;
    pthread_mutex_lock(&g_mu); [g_garbage addObject:object]; pthread_mutex_unlock(&g_mu);
}

arena_mem arena(size_t bytes) {
    size_t n = (bytes + 255) & ~(size_t)255; Chunk *c = g_sub.chunks.lastObject;
    if (!c || c->used + n > c->buf.length) {
        pthread_mutex_lock(&g_mu); c = n <= CHUNK ? g_free_chunks.lastObject : nil; if (c) [g_free_chunks removeLastObject]; pthread_mutex_unlock(&g_mu);
        if (!c) { c = [Chunk new]; c->buf = [g_dev newBufferWithLength:MAX(n, (size_t)CHUNK) options:MTLResourceStorageModeShared]; if (!c->buf) die("submission memory"); }
        c->used = 0; [g_sub.chunks addObject:c];
    }
    arena_mem m = {c->buf, c->used, (uint8_t *)c->buf.contents + c->used, c->buf.gpuAddress + c->used};
    c->used += n; return m;
}

void mtl_sub_begin(void) { @autoreleasepool {
    g_sub.cb = [g_queue commandBuffer]; g_sub.chunks = [NSMutableArray array]; g_sub.counters = [NSMutableArray array]; g_sub.number++;
    un_begin();
} }

static uint64_t gpu_ticks(void) { return guest_ns() * 12 / 625; }   // the console's 19.2 MHz counter, on the guest's clock

static void completed(id<MTLCommandBuffer> cb, uint64_t fence, uint64_t frame, NSArray<NSNumber *> *counters, NSArray<Chunk *> *chunks) {
    if (cb.error) LOG("[red] [nvn] submission %llu failed on the GPU: %s", (unsigned long long)fence, cb.error.localizedDescription.UTF8String);
    for (NSNumber *at in counters) { const uint64_t record[2] = {0, gpu_ticks()}; memcpy((void *)at.unsignedLongValue, record, sizeof record); }
    pthread_mutex_lock(&g_mu);
    for (Chunk *c in chunks) if (c->buf.length == CHUNK) [g_free_chunks addObject:c];
    if (g_time[frame % FRAMES].frame == frame) { g_time[frame % FRAMES].running--; g_time[frame % FRAMES].ms += (cb.GPUEndTime - cb.GPUStartTime) * 1e3; }
    g_done = fence; pthread_cond_broadcast(&g_done_cv);
    pthread_mutex_unlock(&g_mu);
}

uint64_t mtl_sub_commit(void) { @autoreleasepool {
    pass_end(); sub_blit_end(); uploads_commit(); textures_tick();
    pthread_mutex_lock(&g_mu);
    uint64_t fence = ++g_fence, frame = g_frame; NSArray *garbage = g_garbage; g_garbage = [NSMutableArray array];
    if (g_time[frame % FRAMES].frame != frame) { g_time[frame % FRAMES].frame = frame; g_time[frame % FRAMES].running = 0; g_time[frame % FRAMES].ms = 0; }
    g_time[frame % FRAMES].running++;
    pthread_mutex_unlock(&g_mu);
    NSArray<NSNumber *> *counters = g_sub.counters; NSArray<Chunk *> *chunks = g_sub.chunks;
    [g_sub.cb addCompletedHandler:^(id<MTLCommandBuffer> cb) { (void)garbage; completed(cb, fence, frame, counters, chunks); }];
    [g_sub.cb commit];
    g_sub.cb = nil; g_sub.chunks = nil; g_sub.counters = nil;
    return fence;
} }

uint64_t mtl_last_fence(void) { pthread_mutex_lock(&g_mu); uint64_t f = g_fence; pthread_mutex_unlock(&g_mu); return f; }

bool mtl_wait(uint64_t fence, uint64_t timeout_ns) {
    if (timeout_ns > 3600000000000ull) timeout_ns = 3600000000000ull;
    uint64_t end = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + timeout_ns; bool in_time = true;
    pthread_mutex_lock(&g_mu);
    while (g_done < fence && in_time) {
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (now >= end) break;
        struct timespec left = {(time_t)((end - now) / 1000000000ull), (long)((end - now) % 1000000000ull)};
        in_time = pthread_cond_timedwait_relative_np(&g_done_cv, &g_mu, &left) == 0;
    }
    bool done = g_done >= fence; pthread_mutex_unlock(&g_mu); return done;
}
void mtl_finish(void) { while (!mtl_wait(mtl_last_fence(), UINT64_MAX)) {} }
void mtl_drain(void) { @autoreleasepool { id<MTLCommandBuffer> cb = [g_queue commandBuffer]; [cb commit]; [cb waitUntilCompleted]; mtl_finish(); } }

void mtl_set_frame(uint64_t f) { pthread_mutex_lock(&g_mu); g_frame = f; pthread_mutex_unlock(&g_mu); }
double mtl_gpu_ms(uint64_t f) {
    pthread_mutex_lock(&g_mu); bool known = g_time[f % FRAMES].frame == f && !g_time[f % FRAMES].running; double ms = known ? g_time[f % FRAMES].ms : -1;
    pthread_mutex_unlock(&g_mu); return ms;
}
uint64_t mtl_gpu_allocated_mb(void) { return g_dev.currentAllocatedSize >> 20; }

void nvn_be_report_counter(uint64_t addr) { [g_sub.counters addObject:@(addr)]; }

// ---------- Buffer copies ----------
static void copy_buffer(id<MTLBuffer> src, NSUInteger src_off, const void *src_cpu, uint64_t dst, uint64_t n) {
    NSUInteger off; id<MTLBuffer> to = memory_buffer(dst, n, &off); if (!src || !to || !n) return;
    if ((src_off | off | n) & 3) { RED_ONCE("a buffer copy that is not 4-byte aligned"); return; }
    [sub_blit() copyFromBuffer:src sourceOffset:src_off toBuffer:to destinationOffset:off size:n];
    un_copied(src_cpu, dst, n);
}
void nvn_be_copy_b2b(uint64_t src, uint64_t dst, uint64_t n) {
    NSUInteger off = 0; copy_buffer(memory_buffer(src, n, &off), off, (const void *)(uintptr_t)src, dst, n);
}
void nvn_be_update_ub(const void *data, uint64_t dst, uint64_t n) {
    if (un_update(dst, data, n)) return;
    arena_mem m = arena(n); memcpy(m.cpu, data, n); copy_buffer(m.buf, m.off, m.cpu, dst, n);
}
