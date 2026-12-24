// The Vulkan instance, device and memory. A device without VK_EXT_map_memory_placed cannot run the game: its pools must sit at the guest's addresses.
#include "vk.h"

vk_ctx V;
static const char *const k_ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME,
                                    VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
enum { N_EXT = sizeof k_ext / sizeof *k_ext };

static void need_extension(const char *name) {
    static VkExtensionProperties have[512]; static uint32_t n;
    if (!n) { n = 512; vkEnumerateDeviceExtensionProperties(V.pd, NULL, &n, have); }
    for (uint32_t i = 0; i < n; i++) if (!strcmp(have[i].extensionName, name)) return;
    VDIE("%s has no %s", V.props.deviceName, name);
}
static uint32_t queue_family(void) {
    const VkQueueFlags both = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    VkQueueFamilyProperties f[16]; uint32_t n = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &n, f);
    for (uint32_t i = 0; i < n; i++) if ((f[i].queueFlags & both) == both && f[i].timestampValidBits) return i;
    VDIE("no queue family draws, computes and has timestamps");
}
static void device_make(void) {
    for (int i = 0; i < N_EXT; i++) need_extension(k_ext[i]);
    VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT input = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, &placed};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &input};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 f = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    vkGetPhysicalDeviceFeatures2(V.pd, &f);
    if (!placed.memoryMapPlaced || !input.vertexInputDynamicState) VDIE("%s: no placed memory maps or dynamic vertex input", V.props.deviceName);
    f.features.robustBufferAccess = VK_FALSE;   // it costs, and bindings are in range
    placed.memoryMapRangePlaced = VK_FALSE;
    V.unmap_flags = placed.memoryUnmapReserve ? VK_MEMORY_UNMAP_RESERVE_BIT_EXT : 0;
    float priority = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = V.qf, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo ci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
                             .enabledExtensionCount = N_EXT, .ppEnabledExtensionNames = k_ext};
    VK(vkCreateDevice(V.pd, &ci, NULL, &V.dev));
}
void vk_device_init(void) {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "dm", .apiVersion = VK_API_VERSION_1_3};
    const char *const ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, "VK_KHR_android_surface"};
    VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = ext};
    VK(vkCreateInstance(&ii, NULL, &V.inst));
    uint32_t n = 1; if (vkEnumeratePhysicalDevices(V.inst, &n, &V.pd) < 0 || !n) VDIE("no Vulkan device");
    vkGetPhysicalDeviceProperties(V.pd, &V.props); vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mem);
    if (V.props.apiVersion < VK_API_VERSION_1_3) VDIE("%s has no Vulkan 1.3", V.props.deviceName);
    V.qf = queue_family(); device_make();
    vkGetDeviceQueue(V.dev, V.qf, 0, &V.q); pthread_mutex_init(&V.qmu, NULL);
    V.map2 = (PFN_vkMapMemory2KHR)vkGetDeviceProcAddr(V.dev, "vkMapMemory2KHR");
    V.unmap2 = (PFN_vkUnmapMemory2KHR)vkGetDeviceProcAddr(V.dev, "vkUnmapMemory2KHR");
    V.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(V.dev, "vkCmdPushDescriptorSetKHR");
    V.set_vertex_input = (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(V.dev, "vkCmdSetVertexInputEXT");
    VLOG("%s, Vulkan %u.%u.%u, driver %#x", V.props.deviceName, VK_API_VERSION_MAJOR(V.props.apiVersion), VK_API_VERSION_MINOR(V.props.apiVersion),
         VK_API_VERSION_PATCH(V.props.apiVersion), V.props.driverVersion);
}

// ---------- Memory ----------
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < V.mem.memoryTypeCount; i++) if (bits >> i & 1 && (V.mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
uint32_t vk_host_type(uint32_t bits) {
    const VkMemoryPropertyFlags mapped = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, cached = mapped | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    const VkMemoryPropertyFlags want[] = {cached | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, cached, mapped};
    for (int i = 0; i < 3; i++) { uint32_t t = mem_type(bits, want[i]); if (t != UINT32_MAX) return t; }
    VDIE("no mapped coherent memory (types %#x)", bits);
}
VkDeviceMemory vk_alloc(VkDeviceSize n, uint32_t type, const void *next) {
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, .allocationSize = n, .memoryTypeIndex = type}; VkDeviceMemory m;
    return vkAllocateMemory(V.dev, &ai, NULL, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}
VkDeviceMemory vk_alloc_image(VkImage img) {
    VkMemoryRequirements rq; vkGetImageMemoryRequirements(V.dev, img, &rq);
    VkMemoryDedicatedAllocateInfo own = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = img};
    VkDeviceMemory m = vk_alloc(rq.size, mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), &own);
    if (m) VK(vkBindImageMemory(V.dev, img, m, 0));
    return m;
}
VkBuffer vk_buffer(VkDeviceSize n, VkMemoryRequirements *rq) {
    const VkBufferUsageFlags everything = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = everything}; VkBuffer b;
    VK(vkCreateBuffer(V.dev, &bi, NULL, &b)); vkGetBufferMemoryRequirements(V.dev, b, rq);
    return b;
}
vk_hostbuf vk_host_buffer(VkDeviceSize n) {
    VkMemoryRequirements rq; vk_hostbuf h = {.buf = vk_buffer(n, &rq)};
    if (!(h.mem = vk_alloc(rq.size, vk_host_type(rq.memoryTypeBits), NULL))) VDIE("%llu KB of mapped memory refused", (unsigned long long)(n >> 10));
    VK(vkBindBufferMemory(V.dev, h.buf, h.mem, 0)); VK(vkMapMemory(V.dev, h.mem, 0, VK_WHOLE_SIZE, 0, (void **)&h.cpu));
    return h;
}
void vk_host_buffer_free(const vk_hostbuf *b) { vkDestroyBuffer(V.dev, b->buf, NULL); vkFreeMemory(V.dev, b->mem, NULL); }
