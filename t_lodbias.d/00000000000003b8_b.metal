#include <metal_stdlib>
using namespace metal;
struct spvDescriptorSetBuffer0 { texture2d<float> tex [[id(0)]]; sampler texSmplr [[id(1)]]; };
kernel void k(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], device float4 *out [[buffer(1)]])
{ out[0] = spvDescriptorSet0.tex.sample(spvDescriptorSet0.texSmplr, float2(0.5), level(0.0)); }
