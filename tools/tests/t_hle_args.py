"""Host functions the guest calls run on another stack (host/runtime/hstack.S), so they must take every argument in a register: at most 8 integer and
8 floating-point ones, no "..." (which Apple's arm64 passes on the stack), no structure by value. Checked for all of them, by their source."""
import re
import unittest
from collections.abc import Iterator
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
FIRST_PARAMETER = {'HLE': 3, 'HLE_FORCE': 4, 'NVN': 2}   # which argument of the macro it is


def functions(source: str) -> Iterator[tuple[str, list[str]]]:
    """Name and parameters of each function a macro defines or a table of virtual functions (g_..._vt) holds"""
    source = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', source)
    source = re.sub(r'/\*.*?\*/', '', re.sub(r'//.*', '', source), flags=re.S)
    for macro, text in re.findall(r'^(HLE(?:_FORCE)?|NVN)\(([^{;]*)\)\s*\{', source, re.M):
        words = [word.strip() for word in re.sub(r'\([^()]*\)', '', text).split(',')]
        first = FIRST_PARAMETER[macro]
        yield words[0 if macro.startswith('NVN') else first - 1], words[first:]
    for table in re.findall(r'_vt\[\d*\] = \{([^}]*)\}', source):
        for name in re.findall(r'\w+', table):
            if found := re.search(rf'^static [\w *]+\b{name}\(([^{{;]*)\)\s*\{{', source, re.M):
                yield name, [word.strip() for word in found[1].split(',')]


def problem(parameters: list[str]) -> str | None:
    floating = sum(bool(re.match(r'(const )?(float|double)\b[^*]*$', word)) for word in parameters)
    if '...' in parameters:
        return 'takes "..."'
    if any(re.match(r'(const )?(struct|union)\b[^*]*$', word) for word in parameters):
        return 'takes a structure by value'
    return 'takes an argument on the stack' if max(floating, len(parameters) - floating) > 8 else None


class HostArguments(unittest.TestCase):
    def test_finds(self) -> None:
        eight = ', '.join(f'uint64_t a{i}' for i in range(8))
        floats = ', '.join(f'double d{i}' for i in range(8))
        for source, bad in ((f'HLE("x", int, h_x, {eight}, {floats}) {{', False), (f'HLE_FORCE("x", "why, (so)", int, h_x, {eight}, int i) {{', True),
                            (f'NVN(nvnFoo, void, {floats}, float f) {{', True), ('HLE("x", int, h_x, const char *format, ...) {', True),
                            ('HLE("x", int, h_x, struct span s, void (*f)(int, int)) {', True),
                            (f'static int f(void *s, {eight}) {{ }}\nstatic void *const g_a_vt[1] = {{ f }};', True)):
            found = [problem(parameters) is not None for _, parameters in functions(source)]
            self.assertEqual(found, [bad], source)

    def test_sources(self) -> None:
        paths = [path for pattern in ('host/*/*.[cm]', 'gfx/*.c', 'gfx/nvn/*.c', 'gfx/nvn/hle/*.inc', 'games/*/*.c') for path in REPO.glob(pattern)]
        found = [(path.name, name, parameters) for path in paths if 'tests' not in path.parts for name, parameters in functions(path.read_text())]
        self.assertGreater(len(found), 200)
        self.assertEqual([(file, name, bad) for file, name, parameters in found if (bad := problem(parameters))], [])


if __name__ == '__main__':
    unittest.main()
