// Presents: the game's window texture blitted to a swapchain on the app's window, at its aspect ratio over black. The swapchain is sRGB when the
// texture is (a blit into a linear one would write decoded values: too dark). The window comes and goes with the app; a lost surface is an ordinary
// event, made again at a later present.
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include "vk.h"
#include "../../../host/config.h"
#include <android/native_window.h>

ANativeWindow *front_android_window(void);   // android/front_android.c; NULL: none now
void vk_window_gone(void);                   // ... which calls this before the window goes
enum { IMAGES = 16, FRAMES = 4 };
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct {
    ANativeWindow *win;
    VkSurfaceKHR surf;
    VkSwapchainKHR chain;
    VkExtent2D size;
    bool srgb;
    VkImage img[IMAGES];
    VkSemaphore drawn[IMAGES], acquired[FRAMES];
    VkFence fence[FRAMES];
    VkCommandPool pool;
    VkCommandBuffer cb[FRAMES];
    uint32_t frame;
} P;

static void idle(void) {
    pthread_mutex_lock(&V.qmu);
    vkDeviceWaitIdle(V.dev);
    pthread_mutex_unlock(&V.qmu);
}
static void drop_chain(void) {
    if (!P.chain) return;
    idle();
    vkDestroySwapchainKHR(V.dev, P.chain, NULL);
    P.chain = VK_NULL_HANDLE;
}
static void drop_surface(void) {
    drop_chain();
    if (P.surf) vkDestroySurfaceKHR(V.inst, P.surf, NULL);
    P.surf = VK_NULL_HANDLE;
    P.win = NULL;
}
void vk_window_gone(void) {
    pthread_mutex_lock(&g_mu);
    drop_surface();
    pthread_mutex_unlock(&g_mu);
    vk_pipeline_cache_save();   // (the app may be ended from here on)
}
static void frames_init(void) {
    if (P.pool) return;
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = V.qf};
    VK(vkCreateCommandPool(V.dev, &pi, NULL, &P.pool));
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = P.pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FRAMES};
    VK(vkAllocateCommandBuffers(V.dev, &ai, P.cb));
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    for (int i = 0; i < IMAGES; i++) VK(vkCreateSemaphore(V.dev, &si, NULL, &P.drawn[i]));
    for (int i = 0; i < FRAMES; i++) {
        VK(vkCreateSemaphore(V.dev, &si, NULL, &P.acquired[i]));
        VK(vkCreateFence(V.dev, &fi, NULL, &P.fence[i]));
    }
}
static VkSurfaceFormatKHR surface_format(bool srgb) {
    VkFormat want = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    VkSurfaceFormatKHR f[32];
    uint32_t n = 32;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(V.pd, P.surf, &n, f) < 0 || !n) return (VkSurfaceFormatKHR){want, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    for (uint32_t i = 0; i < n; i++)
        if (f[i].format == want) return f[i];
    RED_ONCE("the window has no format %d: colours may be off", (int)want);
    return f[0];
}
static bool make_chain(ANativeWindow *win, bool srgb) {
    frames_init();
    drop_chain();
    if (P.win != win) {
        drop_surface();
        VkAndroidSurfaceCreateInfoKHR si = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, .window = win};
        if (vkCreateAndroidSurfaceKHR(V.inst, &si, NULL, &P.surf) != VK_SUCCESS) return false;
        P.win = win;
    }
    VkSurfaceCapabilitiesKHR cap;
    VkBool32 shows = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(V.pd, V.qf, P.surf, &shows);
    if (!shows || vkGetPhysicalDeviceSurfaceCapabilitiesKHR(V.pd, P.surf, &cap) != VK_SUCCESS) { drop_surface(); return false; }
    VkSurfaceFormatKHR f = surface_format(srgb);
    P.size = cap.currentExtent.width != UINT32_MAX ? cap.currentExtent : (VkExtent2D){(uint32_t)ANativeWindow_getWidth(win), (uint32_t)ANativeWindow_getHeight(win)};
    P.srgb = srgb;
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = P.surf, .minImageCount = cap.minImageCount < 3 ? 3 : cap.minImageCount,
        .imageFormat = f.format, .imageColorSpace = f.colorSpace, .imageExtent = P.size, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .preTransform = cap.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : cap.currentTransform,   // (the compositor turns it)
        .compositeAlpha = cap.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    if (cap.maxImageCount && ci.minImageCount > cap.maxImageCount) ci.minImageCount = cap.maxImageCount;
    uint32_t n = IMAGES;
    VkResult r = vkCreateSwapchainKHR(V.dev, &ci, NULL, &P.chain);
    if (r == VK_SUCCESS) r = vkGetSwapchainImagesKHR(V.dev, P.chain, &n, P.img);
    VLOG("swapchain %ux%u, %u images, format %d: %d", P.size.width, P.size.height, n, (int)f.format, (int)r);
    if (r == VK_SUCCESS) return true;
    drop_surface();
    return false;
}

static void turn(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
        .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}
static void fit(const int src[2], VkOffset3D dst[2]) {   // the largest rectangle of src's shape in the swapchain (within 1%: all of it)
    double shape = (double)src[0] / src[1], window = (double)P.size.width / P.size.height;
    int w = (int)P.size.width, h = (int)P.size.height;
    if (shape > window * 1.01) h = (int)(w / shape);
    else if (window > shape * 1.01) w = (int)(h * shape);
    int x = ((int)P.size.width - w) / 2, y = ((int)P.size.height - h) / 2;
    dst[0] = (VkOffset3D){x, y, 0};
    dst[1] = (VkOffset3D){x + w, y + h, 1};
}
static void record(VkCommandBuffer cb, const vk_img *im, const int crop[4], VkImage to) {
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK(vkBeginCommandBuffer(cb, &bi));
    turn(cb, to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue black = {{0, 0, 0, 1}};
    VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
    turn(cb, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int size[2] = {crop[2] > 0 ? crop[2] : (int)im->w, crop[3] > 0 ? crop[3] : (int)im->h};
    VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{crop[0], crop[1], 0}, {crop[0] + size[0], crop[1] + size[1], 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0}}};
    fit(size, b.dstOffsets);
    vkCmdBlitImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    turn(cb, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    VK(vkEndCommandBuffer(cb));
}
static bool show(const vk_img *im, const int crop[4]) {
    uint32_t f = P.frame++ % FRAMES, i;
    VK(vkWaitForFences(V.dev, 1, &P.fence[f], VK_TRUE, UINT64_MAX));
    VkResult r = vkAcquireNextImageKHR(V.dev, P.chain, UINT64_MAX, P.acquired[f], VK_NULL_HANDLE, &i);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { drop_surface(); return false; }   // (suboptimal: the compositor turns the picture)
    VK(vkResetFences(V.dev, 1, &P.fence[f]));
    record(P.cb[f], im, crop, P.img[i]);
    VkSemaphoreSubmitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = P.acquired[f], .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = P.drawn[i], .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkCommandBufferSubmitInfo cb = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = P.cb[f]};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb,
                        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal};
    vk_queue_submit(&si, P.fence[f]);
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &P.drawn[i], .swapchainCount = 1, .pSwapchains = &P.chain, .pImageIndices = &i};
    pthread_mutex_lock(&V.qmu);
    r = vkQueuePresentKHR(V.q, &pi);
    pthread_mutex_unlock(&V.qmu);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) drop_surface();
    return true;
}
// The frame rate voted for the window, so the compositor can run the panel at it: once it has held for 60 presents, as each change may switch the
// panel's mode and cost frames
static void vote(ANativeWindow *win) {
    static ANativeWindow *voted_win;
    static int want, held, voted;
    int fps = mtl_fps_target();
    if (win != voted_win) { voted_win = win; voted = 0; }
    if (fps != want) { want = fps; held = 0; }
    if (++held < 60 || fps == voted) return;
    voted = fps;
    ANativeWindow_setFrameRate(win, (float)fps, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
}
uint64_t mtl_present(const tex_t *t, double period_s, const int crop[4]) {
    (void)period_s;
    static uint64_t shown;
    const vk_img *im = vk_tex_drawn(t);
    vk_shot_present(t, crop);
    ANativeWindow *win = front_android_window();
    if (!im || !win) return 0;
    bool srgb = im->fmt == VK_FORMAT_R8G8B8A8_SRGB || im->fmt == VK_FORMAT_B8G8R8A8_SRGB;
    pthread_mutex_lock(&g_mu);
    bool ok = P.chain && P.win == win && P.srgb == srgb ? true : make_chain(win, srgb);
    ok = ok && show(im, crop);
    if (ok) vote(win);
    pthread_mutex_unlock(&g_mu);
    return ok ? ++shown : 0;
}
void mtl_present_wait(uint64_t ticket) { (void)ticket; }   // (a present is on the queue before what is submitted after it)
double mtl_presented_time(uint64_t ticket) { (void)ticket; return 0; }

// ---------- Pacing: the frame rate the player and the phone's heat allow; no display link, so the caller's clock paces ----------
static _Atomic int g_fps;
int mtl_fps_target(void) {
    int f = atomic_load(&g_fps);
    return f ? f : (int)dm_cfg()->fps;
}
void mtl_fps_set(int fps) { atomic_store(&g_fps, fps); }
bool mtl_link_active(void) { return false; }
void mtl_link_set_interval(int refreshes) { (void)refreshes; }
bool mtl_link_wait_tick(uint64_t timeout_ns) { (void)timeout_ns; return false; }
