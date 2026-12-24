// Submissions: a ring of slots, each with two command buffers (vk_pre, vk_cb) and a part of the arena. A timeline semaphore carries the submission's
// fence; a thread waits for each in turn, lands its events and counters, then moves the done fence, so the game sees nothing before the GPU is done.
#include "vk.h"
#include "../core/uniforms.h"
#include <time.h>

enum { SLOTS = 8, MAX_POSTS = 64, GPU_FRAMES = 32, SLOT_ARENA = 8 << 20, ARENA_TAIL = 64 << 10 };
typedef struct {
    enum { POST_EVENT, POST_COUNTER } kind;
    union {
        struct { volatile uint32_t *val; uint32_t mode, v; } event;
        uint64_t counter;                     // the record's address
    };
} post_t;
typedef struct {
    VkCommandPool pool;
    VkCommandBuffer cb[2];                    // vk_pre, vk_cb
    uint64_t fence, frame;                    // the submission it last held and the frame that belongs to
    size_t arena_at;
    post_t post[MAX_POSTS];
    int nposts;
} slot_t;
typedef struct after { struct after *next; uint64_t fence; void (*fn)(void *); void *arg; } after_t;

static slot_t g_slots[SLOTS], *g_cur;
static vk_hostbuf g_arena;
static VkSemaphore g_sem;
static VkQueryPool g_times;                   // two timestamps a slot
static VkCommandPool g_now_pool;
static VkCommandBuffer g_now;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static _Atomic uint64_t g_fence;              // the newest committed submission
static uint64_t g_done;                       // the newest completed one; under g_mu, as the rest
static after_t *g_after, **g_after_end = &g_after;
static struct { uint64_t frame; double ms; int running; } g_gpu[GPU_FRAMES];
static _Atomic uint64_t g_frame;

static void land(const post_t *p) {
    switch (p->kind) {
    case POST_EVENT:
        if (p->event.mode == NVN_EVENT_SIGNAL_MODE_ADD) *p->event.val += p->event.v; else *p->event.val = p->event.v;
        break;
    case POST_COUNTER: {
        uint64_t record[2] = {0, guest_ns() * 12 / 625};   // the guest's 19.2 MHz counter
        memcpy((void *)(uintptr_t)p->counter, record, sizeof record);
        break;
    }
    }
}
static double span_ms(uint32_t slot) {
    uint64_t t[2];
    VK(vkGetQueryPoolResults(V.dev, g_times, 2 * slot, 2, sizeof t, t, sizeof *t, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    return t[1] > t[0] ? (double)(t[1] - t[0]) * V.props.limits.timestampPeriod / 1e6 : 0;
}
static after_t *take_after_locked(void) {
    after_t *a = g_after;
    if (!a || a->fence > g_done) return NULL;
    if (!(g_after = a->next)) g_after_end = &g_after;
    return a;
}
static void *completion(void *unused) {
    (void)unused;
    dm_setname_self("dm vk done");
    for (uint64_t next = 1;; next++) {
        pthread_mutex_lock(&g_mu);
        while (atomic_load(&g_fence) < next) pthread_cond_wait(&g_cv, &g_mu);
        pthread_mutex_unlock(&g_mu);
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &g_sem, .pValues = &next};
        VK(vkWaitSemaphores(V.dev, &wi, UINT64_MAX));
        slot_t *s = &g_slots[next % SLOTS];
        double ms = span_ms((uint32_t)(next % SLOTS));
        for (int i = 0; i < s->nposts; i++) land(&s->post[i]);
        pthread_mutex_lock(&g_mu);
        if (g_gpu[s->frame % GPU_FRAMES].frame == s->frame) {
            g_gpu[s->frame % GPU_FRAMES].ms += ms;
            g_gpu[s->frame % GPU_FRAMES].running--;
        }
        g_done = next;
        pthread_cond_broadcast(&g_cv);
        for (after_t *a; (a = take_after_locked());) {
            pthread_mutex_unlock(&g_mu);
            a->fn(a->arg);
            free(a);
            pthread_mutex_lock(&g_mu);
        }
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}
static VkCommandPool pool_make(VkCommandBuffer *cb, uint32_t n) {
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = V.qf};
    VkCommandPool p;
    VK(vkCreateCommandPool(V.dev, &pi, NULL, &p));
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = p, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = n};
    VK(vkAllocateCommandBuffers(V.dev, &ai, cb));
    return p;
}
static void init(void) {
    vk_init();
    VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    VK(vkCreateSemaphore(V.dev, &si, NULL, &g_sem));
    for (int i = 0; i < SLOTS; i++) g_slots[i].pool = pool_make(g_slots[i].cb, 2);
    g_now_pool = pool_make(&g_now, 1);
    VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 * SLOTS};
    VK(vkCreateQueryPool(V.dev, &qi, NULL, &g_times));
    g_arena = vk_host_buffer((VkDeviceSize)SLOTS * SLOT_ARENA + ARENA_TAIL);
    pthread_t th;
    if (pthread_create(&th, NULL, completion, NULL)) VDIE("cannot start the completion thread");
    pthread_detach(th);
}
static void submit_init(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, init);
}

// ---------- Recording ----------
static void begin(VkCommandBuffer cb) {
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK(vkBeginCommandBuffer(cb, &bi));
}
static void barrier(VkCommandBuffer cb, VkPipelineStageFlags2 to, VkAccessFlags2 access) {
    VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = to, .dstAccessMask = access};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &di);
}
void vk_barrier_all(VkCommandBuffer cb) { barrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT); }

static slot_t *cur(void) {
    if (!g_cur) VDIE("a command outside a submission");
    return g_cur;
}
VkCommandBuffer vk_pre(void) { return cur()->cb[0]; }
VkCommandBuffer vk_cb(void) { return cur()->cb[1]; }
VkBuffer vk_arena_buffer(void) { return g_arena.buf; }
VkDeviceSize vk_arena(size_t n, uint8_t **cpu) {
    slot_t *s = cur();
    if (s->arena_at + n > SLOT_ARENA) VDIE("a submission needs more than %d MB of arena", SLOT_ARENA >> 20);
    VkDeviceSize at = (VkDeviceSize)(s - g_slots) * SLOT_ARENA + s->arena_at;
    s->arena_at = (s->arena_at + n + 255) & ~(size_t)255;
    *cpu = g_arena.cpu + at;
    return at;
}

void mtl_sub_begin(void) {
    submit_init();
    uint64_t f = nvn_be_sub_fence();
    slot_t *s = &g_slots[f % SLOTS];
    pthread_mutex_lock(&g_mu);
    while (s->fence > g_done) pthread_cond_wait(&g_cv, &g_mu);
    pthread_mutex_unlock(&g_mu);
    VK(vkResetCommandPool(V.dev, s->pool, 0));
    s->nposts = 0;
    s->arena_at = 0;
    g_cur = s;
    uint32_t q = 2 * (uint32_t)(s - g_slots);
    begin(vk_pre());
    vkCmdResetQueryPool(vk_pre(), g_times, q, 2);
    vkCmdWriteTimestamp2(vk_pre(), VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, g_times, q);
    vk_barrier_all(vk_pre());
    begin(vk_cb());
    vk_barrier_all(vk_cb());
    un_begin();
    vk_tex_sweep();
}
uint64_t mtl_sub_commit(void) {
    nvn_be_pass_end();
    slot_t *s = cur();
    uint64_t f = nvn_be_sub_fence();
    barrier(vk_cb(), VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);   // the CPU reads what the GPU wrote; a Mali showed old data without it
    vkCmdWriteTimestamp2(vk_cb(), VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, g_times, 2 * (uint32_t)(s - g_slots) + 1);
    VkCommandBufferSubmitInfo cbs[2];
    for (int i = 0; i < 2; i++) {
        VK(vkEndCommandBuffer(s->cb[i]));
        cbs[i] = (VkCommandBufferSubmitInfo){VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = s->cb[i]};
    }
    VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_sem, .value = f, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 2, .pCommandBufferInfos = cbs, .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal};
    vk_queue_submit(&si, VK_NULL_HANDLE);
    s->fence = f;
    s->frame = atomic_load(&g_frame);
    g_cur = NULL;
    pthread_mutex_lock(&g_mu);
    typeof(*g_gpu) *g = &g_gpu[s->frame % GPU_FRAMES];
    if (g->frame != s->frame) *g = (typeof(*g_gpu)){.frame = s->frame};
    g->running++;
    atomic_store(&g_fence, f);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    return f;
}
void vk_queue_submit(const VkSubmitInfo2 *si, VkFence fence) {
    pthread_mutex_lock(&V.qmu);
    VK(vkQueueSubmit2(V.q, 1, si, fence));
    pthread_mutex_unlock(&V.qmu);
}
static void post(post_t p) {
    slot_t *s = cur();
    if (s->nposts == MAX_POSTS) VDIE("more than %d events and counters in a submission", MAX_POSTS);
    s->post[s->nposts++] = p;
}
void nvn_be_signal_event(volatile uint32_t *val, uint32_t mode, uint32_t v) { post((post_t){POST_EVENT, .event = {val, mode, v}}); }
void nvn_be_report_counter(uint64_t addr) { post((post_t){POST_COUNTER, .counter = addr}); }

// ---------- Outside submissions ----------
static pthread_mutex_t g_now_mu = PTHREAD_MUTEX_INITIALIZER;
VkCommandBuffer vk_now_begin(void) {
    submit_init();
    pthread_mutex_lock(&g_now_mu);
    VK(vkResetCommandPool(V.dev, g_now_pool, 0));
    begin(g_now);
    vk_barrier_all(g_now);
    return g_now;
}
void vk_now_end(void) {
    barrier(g_now, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    VK(vkEndCommandBuffer(g_now));
    VkCommandBufferSubmitInfo cb = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = g_now};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb};
    vk_queue_submit(&si, VK_NULL_HANDLE);
    pthread_mutex_lock(&V.qmu);
    VK(vkQueueWaitIdle(V.q));
    pthread_mutex_unlock(&V.qmu);
    pthread_mutex_unlock(&g_now_mu);
}
void vk_after(void (*fn)(void *), void *arg) {
    after_t *a = malloc(sizeof *a);
    if (!a) VDIE("no memory");
    pthread_mutex_lock(&g_mu);
    *a = (after_t){NULL, atomic_load(&g_fence) + 1, fn, arg};
    *g_after_end = a;
    g_after_end = &a->next;
    pthread_mutex_unlock(&g_mu);
}

// ---------- Fences ----------
uint64_t nvn_be_sub_fence(void) { return atomic_load(&g_fence) + 1; }
uint64_t mtl_last_fence(void) { return atomic_load(&g_fence); }
bool mtl_wait(uint64_t fence, uint64_t timeout_ns) {
    const uint64_t hour = 3600ull * 1000000000;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    uint64_t ns = (uint64_t)until.tv_nsec + (timeout_ns < hour ? timeout_ns : hour);
    until.tv_sec += (time_t)(ns / 1000000000);
    until.tv_nsec = (long)(ns % 1000000000);
    pthread_mutex_lock(&g_mu);
    while (g_done < fence)
        if (pthread_cond_timedwait(&g_cv, &g_mu, &until)) break;
    bool done = g_done >= fence;
    pthread_mutex_unlock(&g_mu);
    return done;
}
void mtl_finish(void) { mtl_wait(mtl_last_fence(), UINT64_MAX); }
void mtl_drain(void) {
    if (!V.dev) return;
    mtl_finish();
    pthread_mutex_lock(&V.qmu);
    vkQueueWaitIdle(V.q);
    pthread_mutex_unlock(&V.qmu);
}
void mtl_set_frame(uint64_t f) { atomic_store(&g_frame, f); }
double mtl_gpu_ms(uint64_t f) {
    pthread_mutex_lock(&g_mu);
    typeof(*g_gpu) g = g_gpu[f % GPU_FRAMES];
    pthread_mutex_unlock(&g_mu);
    return g.frame != f || g.running ? -1 : g.ms;
}
