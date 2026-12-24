// The Vulkan backend (Android): nvn_backend.h on Vulkan 1.3. A memory pool's pages are device memory mapped at the guest's own addresses, so a GPU
// address is a CPU address. Images stay in the GENERAL layout, and every pass, copy and dispatch ends with a full barrier.
#pragma once
#include <pthread.h>
#include <vulkan/vulkan.h>
#include "../nvn_backend.h"
#include "../core/state.h"

#define VLOG(...) LOG("[vk] " __VA_ARGS__)
#define VDIE(...) die("[vk] " __VA_ARGS__)
#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) VDIE("%s: %d", #x, (int)r_); } while (0)

// ---------- vk_device.c ----------
typedef struct {
    VkInstance inst;
    VkPhysicalDevice pd;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem;
    VkDevice dev;
    VkQueue q;
    uint32_t qf;
    pthread_mutex_t qmu;   // the queue: submissions, presents and texel reads
    VkMemoryUnmapFlagsKHR unmap_flags;
    PFN_vkMapMemory2KHR map2;
    PFN_vkUnmapMemory2KHR unmap2;
    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkCmdSetVertexInputEXT set_vertex_input;
} vk_ctx;
extern vk_ctx V;
void vk_init(void);   // once, on the first use (any thread)
typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *cpu; } vk_hostbuf;
vk_hostbuf vk_host_buffer(VkDeviceSize n);   // mapped, coherent, usable for everything
void vk_host_buffer_free(const vk_hostbuf *b);
VkBuffer vk_buffer(VkDeviceSize n, VkMemoryRequirements *rq);
uint32_t vk_host_type(uint32_t bits);        // the memory type for mapped memory: cached where the device has one
VkDeviceMemory vk_alloc(VkDeviceSize n, uint32_t type, const void *next);   // VK_NULL_HANDLE when refused
VkDeviceMemory vk_alloc_image(VkImage img);

// ---------- vk_submit.c: the submission being recorded ----------
VkCommandBuffer vk_cb(void);
VkCommandBuffer vk_pre(void);                           // what runs before all of vk_cb: new images and uploads, recorded while a pass is open
VkBuffer vk_arena_buffer(void);
VkDeviceSize vk_arena(size_t n, uint8_t **cpu);         // memory of this submission, 256-aligned, with 64 KB readable from its start
void vk_after(void (*fn)(void *), void *arg);           // fn(arg) once the submission being recorded (or the next one) has completed
void vk_barrier_all(VkCommandBuffer cb);                // every earlier access before every later one
void vk_queue_submit(const VkSubmitInfo2 *si, VkFence fence);
VkCommandBuffer vk_now_begin(void);                     // work outside submissions, after everything queued so far
void vk_now_end(void);                                  // ... run and waited for

// ---------- vk_pools.c ----------
bool vk_addr(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off);   // the memory pool's buffer holding [addr, addr + len)

// ---------- vk_fmt.c ----------
VkFormat vk_fmt(int nvn_format, VkComponentMapping *swz);   // VK_FORMAT_UNDEFINED: none; swz may be NULL

// ---------- vk_tex.c ----------
typedef enum { VK_USE_SAMPLED, VK_USE_TARGET, VK_USE_STORAGE } vk_use;
typedef enum { VK_DIM_2D, VK_DIM_2D_ARRAY, VK_DIM_CUBE, VK_DIM_CUBE_ARRAY, VK_DIM_3D } vk_dim;   // a shader's declaration (dmsh_vk.py dim_of)
typedef struct { view_t v; uint8_t use, dim; } vk_view_key;
enum { VK_MAX_VIEWS = 64 };
typedef struct {
    uint64_t at;              // its storage's address (its serial when it has none) and its description: what tells images apart
    nvn_texdesc d;
    const uint8_t *mem;
    uint32_t size;
    int refs;                 // live texture objects on it
    uint64_t last_use;        // the newest submission that used it
    VkImage img;
    VkDeviceMemory memory;
    VkImageType type;
    VkFormat fmt;
    VkImageAspectFlags aspect;
    uint32_t w, h, depth, layers, levels;
    bool refused;             // the device cannot make it
    bool filters;             // the device filters its format linearly
    bool gpu_written;         // rendered, cleared or copied into: its storage no longer tells its content
    bool uploaded;            // its storage's content is in it, as hashed at the submission `checked`
    uint64_t hash, checked;
    int nviews;
    struct { vk_view_key key; VkImageView view; } views[VK_MAX_VIEWS];
} vk_img;
vk_img *vk_tex(const tex_t *t);            // a texture object's image, made on first use; NULL: none
const vk_img *vk_tex_drawn(const tex_t *t);   // ... when the GPU has written it, else NULL (any time)
void vk_tex_sweep(void);                   // a submission starts: images long without a texture object go
void vk_tex_upload(vk_img *im);            // before the GPU reads it: its storage's content, if that changed
VkImageView vk_tex_view(vk_img *im, const view_t *v, vk_use use, vk_dim dim);   // v may be NULL; VK_NULL_HANDLE: it cannot be viewed so
VkImageView vk_empty_view(vk_dim dim);     // of an image of zeros
bool vk_tex_by_id(uint32_t id, tex_t *t, view_t *v);   // the texture pool's entry
bool vk_samp_by_id(uint32_t id, samp_par *p);
typedef struct { VkImageSubresourceLayers sub; VkOffset3D at; VkExtent3D ext; } vk_place;
vk_place vk_place_of(const vk_img *im, unsigned level, unsigned layer, const NVNcopyRegion *r);

// ---------- vk_shader.c: the shader bundle gfx/tools/dmsh_vk.py writes ----------
typedef enum { VK_K_CBUF = 1, VK_K_SUPPORT = 2, VK_K_C1 = 3, VK_K_C2 = 5, VK_K_SBUF = 6, VK_K_TEX = 7, VK_K_IMG = 8, VK_K_TEXI = 10 } vk_kind;
typedef struct { vk_kind kind; VkDescriptorType type; uint32_t binding; int reg, sampler; vk_dim dim; bool written; } vk_bind;   // reg: the NVN slot; sampler: -1 none
enum { VK_SH_MAXB = 64 };
typedef struct {
    int stage;                              // STAGE_VERTEX, STAGE_PIXEL, STAGE_COMPUTE
    VkShaderModule mod;                     // VK_NULL_HANDLE: the shader cannot be used
    int nb, nin;
    vk_bind b[VK_SH_MAXB];
    uint8_t in[32];                         // the vertex attributes read
    uint32_t outs;                          // bit i: writes colour i
    const uint8_t *c1; uint32_t c1_len;     // its constants
} vk_sh;
const vk_sh *vk_shader(uint64_t key);       // as in S.shader; NULL: missing (said once a shader)

// ---------- vk_bind.c ----------
enum { VK_QUADS = 65536 };                  // quads the shared indices cover
void vk_bind_init(void);
VkPipelineLayout vk_layout(const vk_sh *const *sh, int n);
bool vk_bind_resources(VkCommandBuffer cb, VkPipelineBindPoint at, VkPipelineLayout layout, const vk_sh *const *sh, int n);   // false: nothing may run
VkBuffer vk_zero_buffer(void);              // 64 KB of zeros
VkBuffer vk_quad_indices(void);             // quad q: 4q + {0, 1, 2, 0, 2, 3}, 32-bit
static inline VkCompareOp vk_compare_op(int f) { return f >= NVN_DEPTH_FUNC_NEVER && f <= NVN_DEPTH_FUNC_ALWAYS ? (VkCompareOp)(f - NVN_DEPTH_FUNC_NEVER) : VK_COMPARE_OP_ALWAYS; }

// ---------- vk_draw.c, vk_present.c, vk_shot.c ----------
void vk_pipeline_cache_save(void);
void vk_shot_present(const tex_t *t, const int crop[4]);   // the screenshots due at this present
