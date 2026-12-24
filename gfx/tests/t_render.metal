// t_render.m's shaders: each reads one argument buffer, as the translator's do
#include <metal_stdlib>
using namespace metal;
struct Input { float4 at [[attribute(0)]]; };
struct Position { float4 at [[position]]; };
vertex Position position(Input in [[stage_in]]) { return {float4(in.at.xy, 0.5, 1)}; }

struct Flat { constant float4 *color [[id(0)]]; };
fragment float4 flat_color(constant Flat &args [[buffer(0)]]) { return args.color[0]; }

struct Texel { texture2d<float> picture [[id(0)]]; sampler s [[id(1)]]; constant float4 *constants [[id(2)]]; };
fragment float4 texel(Position in [[stage_in]], constant Texel &args [[buffer(0)]]) {   // (constants[0].x is 1)
    float2 size = float2(args.picture.get_width(), args.picture.get_height());
    return args.picture.sample(args.s, in.at.xy / size * args.constants[0].x);
}

struct Add { device uint *words [[id(0)]]; constant float4 *constants [[id(1)]]; };
kernel void add(constant Add &args [[buffer(0)]], uint i [[thread_position_in_grid]]) { args.words[i] += uint(args.constants[0].x); }
