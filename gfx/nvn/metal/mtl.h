// The Metal backend (the classic API: macOS 15, iOS 18 and later, the Simulator). Memory pools are zero-copy buffers, textures are private and filled
// from their storage, a submission is one command buffer, uniform data and argument buffers live in its arena. Metal's own tracking orders passes and
// copies; whatever a shader reaches through an argument buffer is declared with useResource.
#pragma once
#import <Metal/Metal.h>
#include "../core/core.h"
#include "../core/state.h"
#include "../core/uniforms.h"
#include "../nvn_backend.h"

extern id<MTLDevice> g_dev;
extern id<MTLCommandQueue> g_queue;   // the only one: WaitSync and WaitEvent are no-ops because everything runs in submission order

// ---------- submit.m ----------
typedef struct { __unsafe_unretained id<MTLBuffer> buf; NSUInteger off; uint8_t *cpu; uint64_t gpu; } arena_mem;
arena_mem arena(size_t bytes);                      // memory of this submission, 256-byte aligned
id<MTLCommandBuffer> sub_commands(void);            // its command buffer
id<MTLBlitCommandEncoder> sub_blit(void);           // the open copy encoder (ends the render pass)
void sub_blit_end(void);
uint64_t sub_number(void);                          // counts submissions
void retire(id object);                             // kept until the GPU has finished everything submitted up to and with this submission (any thread)

// ---------- memory.m ----------
id<MTLBuffer> memory_buffer(uint64_t addr, uint64_t len, NSUInteger *off);   // the pool's buffer over [addr, addr + len); nil (red once): in no pool

// ---------- texture.m ----------
typedef enum { TEX_READ, TEX_DRAW, TEX_DRAW_CLEARED } tex_use;   // read or copied | a pass's target | ... whose contents the pass clears first
id<MTLTexture> texture_of(const tex_t *t, tex_use use);
id<MTLTexture> texture_bound(int id, MTLTextureType type);       // a descriptor's view for a shader that declares `type`; a black one when it cannot be had
id<MTLSamplerState> sampler_bound(int id);
MTLPixelFormat texture_view_format(const tex_t *t, const view_t *view, bool has_view);
void textures_tick(void);                                        // once a submission: lets go of finalized textures

// ---------- upload.m ----------
bool upload_texture(id<MTLTexture> to, const tex_t *t);          // from t's storage, before this submission's commands
void uploads_commit(void);

// ---------- shader.m ----------
typedef enum { BIND_UNIFORM, BIND_TEXTURE, BIND_SAMPLER, BIND_STORAGE, BIND_IMAGE, BIND_CONSTANTS, BIND_SUPPORT, BIND_DRIVER } bind_kind;
typedef struct { bind_kind kind; uint8_t slot, arg; bool writes; MTLTextureType type; } shader_binding;   // arg: its index in the argument buffer
@interface Shader : NSObject {
@public
    id<MTLFunction> fn; id<MTLLibrary> lib; NSString *key;
    shader_binding bind[32]; int nbind, nargs;
    uint32_t inputs, int_inputs; NSString *int_entry;   // vertex: attribute locations read; those the variant `int_entry` takes as integers
    uint32_t colors;                                    // pixel: the targets written
    id<MTLBuffer> constants;                            // the shader's own constant bank, zeros to its declared 64 KiB
    MTLSize group;                                      // compute: threads a group
}
@end
Shader *shader_get(uint64_t key);   // nil: none, or it cannot be loaded (red once)

// ---------- pipeline.m ----------
typedef struct { MTLPixelFormat color[8], depth, stencil; uint32_t samples; } pass_formats;
id<MTLRenderPipelineState> pipeline_get(const pass_formats *f);          // for S
id<MTLDepthStencilState> depth_stencil_get(const pass_formats *f);
void pipelines_warm(void);          // the pipelines of earlier runs, made on a background thread

// ---------- pass.m / present.m ----------
void pass_end(void);
void present_init(void);
