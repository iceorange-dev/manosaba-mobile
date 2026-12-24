"""gfx/tools/dmsh_vk.py without the translator: the bundle, a module's moved bindings and added capabilities, a pixel shader's reflection (with the
NDK's glslc and spirv-cross); with the workspace's captures and translator, one shader whose lane shuffle must stay inside Maxwell's warp of 32."""
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import cast

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent / 'gfx/tools'))

import dmsh_vk
from dmsh_vk import Binding

NDK = dmsh_vk.SPIRV_VAL.parent
CAPTURES = dmsh_vk.DM_ROOT / 'shextract'
CAPABILITY, IMAGE_TYPE, DECORATE = 17, 25, 71
PIXEL_SHADER = """#version 450
layout(binding = 0) uniform support_buffer { vec4 x; } a;
layout(binding = 1) uniform fp_c4 { vec4 y; } b;
layout(binding = 2) buffer fp_s1 { vec4 z[]; } c;
layout(binding = 3) uniform sampler2DArray fp_t_cb2_%X;
layout(location = 0) in vec4 v;
layout(location = 0) out vec4 o;
void main() { o = a.x + b.y + texture(fp_t_cb2_%X, v.xyz); c.z[1] = v; }
"""


def instruction(operation: int, *operands: int) -> list[int]:
    return [len(operands) + 1 << 16 | operation, *operands]


def module(*instructions: list[int]) -> bytes:
    words = [0x07230203, 0x10500, 0, 100, 0, *(word for one in instructions for word in one)]
    return struct.pack(f'<{len(words)}I', *words)


class Bundle(unittest.TestCase):
    def test_bundle(self) -> None:
        shaders = [(0x30, 1, b'four', b'abc'), (0x10, 0, b'eightbyt', b''), (0x40, 1, b'four', b'abc')]
        bundle = dmsh_vk.pack_bundle(shaders)
        self.assertEqual(struct.unpack_from('<4sII', bundle), (b'DMVK', 1, 3))
        read: list[tuple[int, int, bytes, bytes]] = []
        for key, stage, at, size, reflection, length in struct.iter_unpack('<QIIIII', bundle[12:12 + 3 * 28]):
            self.assertEqual((at % 4, reflection % 4), (0, 0))
            read.append((key, stage, bundle[at:at + size], bundle[reflection:reflection + length]))
        self.assertEqual(read, sorted(shaders))
        self.assertEqual(len(bundle), 12 + 3 * 28 + 8 + 4 + 4)   # the twins' bytes once

    def test_patch(self) -> None:
        shader, binding, group = instruction(CAPABILITY, 1), instruction(DECORATE, 9, 33, 3), instruction(DECORATE, 9, 34, 0)
        formatless, known = (instruction(IMAGE_TYPE, 7, 6, 1, 0, 0, 0, 2, form) for form in (0, 1))
        added = [instruction(CAPABILITY, 55), instruction(CAPABILITY, 56)]
        moved = instruction(DECORATE, 9, 33, 67)
        self.assertEqual(dmsh_vk.patch_module(module(shader, binding, group, formatless), 64), module(*added, shader, moved, group, formatless))
        self.assertEqual(dmsh_vk.patch_module(module(shader, known), 64), module(shader, known))

    def test_dimensions(self) -> None:
        names = ('sampler2DArrayShadow', 'isamplerCube', 'image3D', 'uimage2DArray', 'something')
        self.assertEqual([dmsh_vk.dim_of(name) for name in names], [1, 2, 4, 1, 0])

    @unittest.skipUnless((NDK / 'glslc').exists(), 'no NDK')
    def test_reflection(self) -> None:
        names = dmsh_vk.game_ns('manosaba')
        handle = (cast(int, names['TEX_BASE']) + 8 * 3) // 4   # texture slot 3
        done = subprocess.run([str(NDK / 'glslc'), '-fshader-stage=frag', '--target-env=vulkan1.3', '-o', '-', '-'],
                              input=(PIXEL_SHADER % (handle, handle)).encode(), capture_output=True, check=True)
        translated = dmsh_vk.Translated(sbufs=[{'binding': 2, 'cb_slot': 0, 'cb_offset': (0x510 + 16) // 4, 'flags': 1}])
        found = dmsh_vk.reflect('t', 'ps', dmsh_vk.patch_module(done.stdout, 64), translated, cast(dmsh_vk.Decode, names['decode_tex']))
        want = [Binding(2, 6, 64, 1, -1, -1, 0, 0, 0), Binding(1, 6, 65, 1, 1, -1, 0, 0, 0), Binding(6, 7, 66, 1, 1, -1, 1, 0, 0),
                Binding(7, 1, 67, 1, 3, -1, 0, 0, 1)]
        self.assertEqual((sorted(found[0], key=lambda binding: binding.binding), *found[1:]), (want, [], [(0, 0)], []))

    @unittest.skipUnless(CAPTURES.is_dir() and Path(dmsh_vk.XLATE).exists(), 'no captures or no translator')
    def test_lanes(self) -> None:
        key = '0086622fe9de813d'   # swaps values across a quad by lane number
        with tempfile.TemporaryDirectory() as folder:
            for kind in ('ctl', 'data'):
                (Path(folder) / f'{key}.{kind}').symlink_to(CAPTURES / f'{key}.{kind}')
            os.environ.setdefault('DOTNET_ROOT', '/opt/homebrew/opt/dotnet/libexec')
            made, = dmsh_vk.Translator('manosaba', dmsh_vk.captures(Path(folder)), Path(folder)).run()
        if isinstance(made, dmsh_vk.Failed):
            self.fail(f'{made.step}: {made.reason}')
        text = subprocess.run([str(NDK / 'spirv-dis'), '-'], input=made.module, capture_output=True, check=True).stdout.decode()
        mask = re.search(r'(%\w+) = OpConstant %\w+ 96\n', text)   # the lane number & 96: the warp's first lane
        self.assertTrue(mask and re.search(rf'OpBitwiseAnd %\w+ .*{mask[1]}\b', text) and 'OpGroupNonUniformShuffle' in text)


if __name__ == '__main__':
    unittest.main()
