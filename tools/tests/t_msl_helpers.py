"""gfx/tools/msl_helpers.py: spirv-cross's arithmetic helpers inlined, its fast:: min, max and clamp made precise. What they compute on the GPU:
gfx/tests/t_fpcontract.m and t_wide_loads.m."""
# pyright: standard
# (msl_helpers.py is part of the shader chain and says no types)
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent / 'gfx/tools'))

import msl_helpers

HELPER = 'template<typename T>\n{}T spvFAdd(T l, T r)\n{{\n{}    return fma(T(1), l, r);\n}}\n'


class Helpers(unittest.TestCase):
    def test_inline(self) -> None:
        inlined = HELPER.format('inline __attribute__((always_inline)) ', '#pragma clang fp contract(off)\n')
        self.assertEqual(msl_helpers.inline_helpers(HELPER.format('[[clang::optnone]] ', '')), inlined)
        self.assertEqual(msl_helpers.inline_helpers(inlined), inlined)

    def test_precise(self) -> None:
        source = 'fast::min(a, fast::max(b, 1.0)) + fast::clamp(c, 0.0, 1.0) + fast::normalize(d).x + float(min(i, 3))'
        want = 'precise::min(a, precise::max(b, 1.0)) + precise::clamp(c, 0.0, 1.0) + fast::normalize(d).x + float(min(i, 3))'
        self.assertEqual(msl_helpers.precise_minmax(source), (want, 3))
        self.assertEqual(msl_helpers.precise_minmax(want), (want, 0))


if __name__ == '__main__':
    unittest.main()
