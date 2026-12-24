// Submissions: a ring of slots, each with two command buffers (vk_pre, vk_cb) and a part of the arena. A timeline semaphore carries the submission's
// fence; a thread waits for each in turn, writes its counters, then moves the done fence, so the game sees nothing before the GPU is done.
#include "vk.h"
#include "../core/uniforms.h"
#include <time.h>

enum { SLOTS = 8, MAX_COUNTERS = 64, GPU_FRAMES = 32, SLOT_ARENA = 8 << 20, ARENA_TAIL = 64 << 10 };
typedef struct {
    VkCommandPool pool; VkCommandBuffer cb[2];      // vk_pre, vk_cb
    uint64_t fence, frame; size_t arena_at;         // the submission it last held, and the frame that belongs to
    uint64_t counter[MAX_COUNTERS]; int ncounters;  // the records' addresses
} slot_t;
typedef struct after { struct after *next; uint64_t fence; void (*fn)(void *); void *arg; } after_t;

static slot_t g_slots[SLOTS], *g_cur;
static vk_hostbuf g_arena;
static VkSemaphore g_sem;
static VkQueryPool g_times;                         // two timestamps a slot
static VkCommandPool g_now_pool; static VkCommandBuffer g_now;
static _Atomic uint64_t g_fence, g_frame;           // the newest committed submission; the game's frame
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;   // for what follows
static uint64_t g_done;                             // the newest completed submission
static after_t *g_after, **g_after_end = &g_after;
static struct gpu_time { uint64_t frame; double ms; int running; } g_gpu[GPU_FRAMES];

// ---------- Completion ----------
static double span_ms(uint32_t slot) {
    uint64_t t[2]; VK(vkGetQueryPoolResults(V.dev, g_times, 2 * slot, 2, sizeof t, t, sizeof *t, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    return t[1] > t[0] ? (double)(t[1] - t[0]) * (double)V.props.limits.timestampPeriod / 1e6 : 0;
}
static after_t *take_after_locked(void) {
    after_t *a = g_after; if (!a || a->fence > g_done) return NULL;
    if (!(g_after = a->next)) g_after_end = &g_after;
    return a;
}
static void *completion(void *unused) {
    dm_setname_self("dm vk done");
    for (uint64_t next = 1;; next++) {
        pthread_mutex_lock(&g_mu); while (atomic_load(&g_fence) < next) pthread_cond_wait(&g_cv, &g_mu); pthread_mutex_unlock(&g_mu);
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &g_sem, .pValues = &next};
        VK(vkWaitSemaphores(V.dev, &wi, UINT64_MAX));
        slot_t *s = &g_slots[next % SLOTS]; struct gpu_time *g = &g_gpu[s->frame % GPU_FRAMES]; double ms = span_ms((uint32_t)(next % SLOTS));
        const uint64_t record[2] = {0, guest_ns() * 12 / 625};   // {the count, the guest's 19.2 MHz time}
        for (int i = 0; i < s->ncounters; i++) memcpy((void *)(uintptr_t)s->counter[i], record, sizeof record);
        pthread_mutex_lock(&g_mu);
        if (g->frame == s->frame) { g->ms += ms; g->running--; }
        g_done = next; pthread_cond_broadcast(&g_cv);
        for (after_t *a; (a = take_after_locked());) { pthread_mutex_unlock(&g_mu); a->fn(a->arg); free(a); pthread_mutex_lock(&g_mu); }
        pthread_mutex_unlock(&g_mu);
    }
    return unused;
}
void vk_after(void (*fn)(void *), void *arg) {
    after_t *a = malloc(sizeof *a); if (!a) VDIE("no memory");
    pthread_mutex_lock(&g_mu); *a = (after_t){NULL, vk_sub_fence(), fn, arg}; *g_after_end = a; g_after_end = &a->next; pthread_mutex_unlock(&g_mu);
}
static VkCommandPool pool_make(VkCommandBuffer *cb, uint32_t n) {
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = V.qf};
    VkCommandPool p; VK(vkCreateCommandPool(V.dev, &pi, NULL, &p));
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = p, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = n};
    VK(vkAllocateCommandBuffers(V.dev, &ai, cb)); return p;
}
void mtl_init(void) {
    vk_device_init();
    VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type}; VK(vkCreateSemaphore(V.dev, &si, NULL, &g_sem));
    VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 * SLOTS};
    VK(vkCreateQueryPool(V.dev, &qi, NULL, &g_times));
    for (int i = 0; i < SLOTS; i++) g_slots[i].pool = pool_make(g_slots[i].cb, 2);
    g_now_pool = pool_make(&g_now, 1);
    g_arena = vk_host_buffer((VkDeviceSize)SLOTS * SLOT_ARENA + ARENA_TAIL);
    vk_bind_init();
    pthread_t th; if (pthread_create(&th, NULL, completion, NULL)) VDIE("cannot start the completion thread");
    pthread_detach(th);
}

// ---------- Recording ----------
void vk_begin(VkCommandBuffer cb) {
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK(vkBeginCommandBuffer(cb, &bi));
}
static void barrier(VkCommandBuffer cb, VkPipelineStageFlags2 to, VkAccessFlags2 access) {
    VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = to, .dstAccessMask = access};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb}; vkCmdPipelineBarrier2(cb, &di);
}
void vk_barrier_all(VkCommandBuffer cb) { barrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT); }
// The CPU reads what the GPU wrote: an Adreno shows it without this barrier, a Mali has not
static void barrier_host(VkCommandBuffer cb) { barrier(cb, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT); }

static slot_t *cur(void) { if (!g_cur) VDIE("a command outside a submission"); return g_cur; }
VkCommandBuffer vk_pre(void) { return cur()->cb[0]; }
VkCommandBuffer vk_cb(void) { return cur()->cb[1]; }
VkBuffer vk_arena_buffer(void) { return g_arena.buf; }
VkDeviceSize vk_arena(size_t n, uint8_t **cpu) {
    slot_t *s = cur(); if (s->arena_at + n > SLOT_ARENA) VDIE("a submission needs more than %d MB of arena", SLOT_ARENA >> 20);
    VkDeviceSize at = (VkDeviceSize)(s - g_slots) * SLOT_ARENA + s->arena_at;
    s->arena_at = (s->arena_at + n + 255) & ~(size_t)255; *cpu = g_arena.cpu + at; return at;
}
void nvn_be_report_counter(uint64_t addr) {
    slot_t *s = cur(); if (s->ncounters < MAX_COUNTERS) s->counter[s->ncounters++] = addr; else RED_ONCE("more than %d counters in a submission", MAX_COUNTERS);
}

void mtl_sub_begin(void) {
    slot_t *s = &g_slots[vk_sub_fence() % SLOTS]; uint32_t q = 2 * (uint32_t)(s - g_slots);
    pthread_mutex_lock(&g_mu); while (s->fence > g_done) pthread_cond_wait(&g_cv, &g_mu); pthread_mutex_unlock(&g_mu);
    VK(vkResetCommandPool(V.dev, s->pool, 0));
    s->ncounters = 0; s->arena_at = 0; g_cur = s;
    vk_begin(vk_pre()); vkCmdResetQueryPool(vk_pre(), g_times, q, 2);
    vkCmdWriteTimestamp2(vk_pre(), VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, g_times, q); vk_barrier_all(vk_pre());
    vk_begin(vk_cb()); vk_barrier_all(vk_cb());
    un_begin(); vk_tex_sweep();
}
uint64_t mtl_sub_commit(void) {
    nvn_be_pass_end();
    slot_t *s = cur(); uint64_t f = vk_sub_fence();
    barrier_host(vk_cb()); vkCmdWriteTimestamp2(vk_cb(), VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, g_times, 2 * (uint32_t)(s - g_slots) + 1);
    VkCommandBufferSubmitInfo cb[2] = {{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = s->cb[0]},
                                       {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = s->cb[1]}};
    for (int i = 0; i < 2; i++) VK(vkEndCommandBuffer(s->cb[i]));
    VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_sem, .value = f, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 2, .pCommandBufferInfos = cb,
                        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal};
    vk_queue_submit(&si, VK_NULL_HANDLE);
    s->fence = f; s->frame = atomic_load(&g_frame); g_cur = NULL;
    struct gpu_time *g = &g_gpu[s->frame % GPU_FRAMES];
    pthread_mutex_lock(&g_mu);
    if (g->frame != s->frame) *g = (struct gpu_time){.frame = s->frame};
    g->running++; atomic_store(&g_fence, f); pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    return f;
}
void vk_queue_submit(const VkSubmitInfo2 *si, VkFence fence) {
    pthread_mutex_lock(&V.qmu); VK(vkQueueSubmit2(V.q, 1, si, fence)); pthread_mutex_unlock(&V.qmu);
}
static void queue_idle(void) { pthread_mutex_lock(&V.qmu); vkQueueWaitIdle(V.q); pthread_mutex_unlock(&V.qmu); }
VkCommandBuffer vk_now_begin(void) { VK(vkResetCommandPool(V.dev, g_now_pool, 0)); vk_begin(g_now); vk_barrier_all(g_now); return g_now; }
void vk_now_end(void) {
    barrier_host(g_now); VK(vkEndCommandBuffer(g_now));
    VkCommandBufferSubmitInfo cb = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = g_now};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb};
    vk_queue_submit(&si, VK_NULL_HANDLE); queue_idle();
}

// ---------- Fences ----------
uint64_t vk_sub_fence(void) { return atomic_load(&g_fence) + 1; }
uint64_t mtl_last_fence(void) { return atomic_load(&g_fence); }
bool mtl_wait(uint64_t fence, uint64_t timeout_ns) {
    const uint64_t second = 1000000000, longest = 3600 * second;
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until);
    uint64_t ns = (uint64_t)until.tv_nsec + (timeout_ns < longest ? timeout_ns : longest);
    until.tv_sec += (time_t)(ns / second); until.tv_nsec = (long)(ns % second);
    pthread_mutex_lock(&g_mu);
    while (g_done < fence && !pthread_cond_timedwait(&g_cv, &g_mu, &until)) {}
    bool done = g_done >= fence; pthread_mutex_unlock(&g_mu); return done;
}
void mtl_finish(void) { mtl_wait(mtl_last_fence(), UINT64_MAX); }
void mtl_drain(void) { if (V.dev) { mtl_finish(); queue_idle(); } }   // (the app may go to the background before the game has a device)
void mtl_set_frame(uint64_t f) { atomic_store(&g_frame, f); }
double mtl_gpu_ms(uint64_t f) {
    pthread_mutex_lock(&g_mu); struct gpu_time g = g_gpu[f % GPU_FRAMES]; pthread_mutex_unlock(&g_mu);
    return g.frame != f || g.running ? -1 : g.ms;
}
