#!/usr/bin/env python3
"""t_vk.c's shader bundle, mk_vk_bundle.py <out>: a vertex, a pixel and a compute shader in GLSL under the translator's names, compiled by the NDK's
glslc, their bindings moved and reflected by gfx/tools/dmsh_vk.py as the game's are. Keys: "test", then 1 vertex, 2 pixel, 5 compute."""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / 'gfx' / 'tools'))
import dmsh_vk  # noqa: E402  (found through the line above)

GLSLC = Path(os.environ.get('NDK', '/opt/homebrew/share/android-ndk')) / 'shader-tools' / 'darwin-x86_64' / 'glslc'
KEY = 0x74657374 << 32
VERTEX = """#version 450
layout(location = 0) in vec4 a_pos;
void main() { gl_Position = a_pos; }
"""
PIXEL = """#version 450
layout(set = 0, binding = 0) uniform fp_c3 { vec4 color; } u;
layout(set = 0, binding = 1) uniform sampler2D fp_t_cb2_TEX3;
layout(location = 0) out vec4 o;
void main() { o = u.color * texture(fp_t_cb2_TEX3, vec2(0.5)); }
"""
COMPUTE = """#version 450
layout(local_size_x = 4) in;
layout(set = 0, binding = 1) buffer cp_s0 { uint v[]; } sb;
layout(set = 0, binding = 2) uniform sampler2D cp_t_tcb_IMG0;
layout(set = 0, binding = 3) uniform writeonly image2D cp_i_cb2_IMG1_;
void main() {
    uint i = gl_GlobalInvocationID.x;
    sb.v[i] = i + 1000u;
    if (i == 0u) sb.v[64] = uint(texelFetch(cp_t_tcb_IMG0, ivec2(0), 0).g * 255.0 + 0.5);
    imageStore(cp_i_cb2_IMG1_, ivec2(int(i), 0), vec4(float(16u * i) / 255.0, 0.0, 0.0, 1.0));
}
"""


def compile_glsl(source: str, stage: str) -> bytes:
    with tempfile.TemporaryDirectory() as folder:
        glsl, spv = Path(folder, 'shader.glsl'), Path(folder, 'shader.spv')
        glsl.write_text(source)
        subprocess.run([GLSLC, f'-fshader-stage={stage}', '--target-env=vulkan1.3', '-o', spv, glsl], check=True, stdin=subprocess.DEVNULL)
        return spv.read_bytes()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    out: Path = parser.parse_args().out
    game = dmsh_vk.game_ns('manosaba')
    # The word of a slot's handle in c[2], as the translator puts it into a texture's name
    words = {'TEX3': game['TEX_BASE'] // 4 + 6, 'IMG0': game['IMG_BASE'] // 4, 'IMG1': game['IMG_BASE'] // 4 + 2}
    storage = {'sbufs': [{'binding': 1, 'cb_slot': 0, 'cb_offset': 0x310 // 4, 'flags': 1}]}   # slot 0, written (the compute table at c[0] + 0x310)
    shaders = []
    for number, stage, name, source, resources in ((1, 'vs', 'vert', VERTEX, {}), (2, 'ps', 'frag', PIXEL, {}), (5, 'cs', 'comp', COMPUTE, storage)):
        for slot, word in words.items():
            source = source.replace(slot, f'{word:X}')
        module = dmsh_vk.patch_module(compile_glsl(source, name), dmsh_vk.SHIFT[stage])
        binds, inputs, outputs, unknown = dmsh_vk.reflect(f'{KEY + number:016x}', stage, module, resources, game['decode_tex'])
        if unknown:
            sys.exit(f'[red] {name}: bindings not understood: {unknown}')
        shaders.append((KEY + number, dmsh_vk.STAGE_NO[stage], module, dmsh_vk.pack_refl(binds, inputs, outputs, b'', None)))
    out.write_bytes(dmsh_vk.pack_bundle(shaders))


if __name__ == '__main__':
    main()
