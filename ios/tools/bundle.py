"""What the Xcode project is generated from: Gen/ (the host's sources, the rewritten modules as code, tables, shaders, icon, names) and its spec."""
import json
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.extend(str(Path(__file__).resolve().parent.parent.parent / folder) for folder in ('ios/tools', 'tools'))

from problem import Problem

REPO = Path(__file__).resolve().parent.parent.parent
PAGE = 0x4000
MAC_FRAMEWORKS = ('Cocoa', 'IOKit')
FREE_TEAMS_CANNOT_SIGN = ('kernel.extended-virtual-addressing', 'sustained-execution', 'icloud-container-identifiers', 'icloud-services',
                          'ubiquity-container-identifiers')


def host_settings(gen: Path, game: str) -> list[str]:
    """The host as host/Makefile compiles it: its sources linked into Gen (not the Mac's own, *_mac.*), its include paths and flags as xcconfig lines.
    main.c is by itself, as the app has a main of its own (project.yml renames this one)"""
    make = ['make', '-s', '-C', str(REPO / 'host'), f'GAME={game}']
    subprocess.run([*make, 'profile'], check=True)
    command = subprocess.run([*make, '-n', '-B', 'dmhost'], capture_output=True, text=True, check=True).stdout
    words = shlex.split(next(line for line in command.splitlines() if line.startswith('clang ')))

    def path(word: str) -> Path:
        return Path(os.path.normpath(REPO / 'host' / word))

    sources = [path(word) for word in words if word.endswith(('.c', '.m', '.S'))]
    frameworks = [name for flag, name in zip(words, words[1:], strict=False) if flag == '-framework' and name not in MAC_FRAMEWORKS]
    (gen / 'src').mkdir()
    (gen / 'main').mkdir()
    for source in sources:
        if source == REPO / 'host/runtime/main.c':
            (gen / 'main/main.c').symlink_to(source)
        elif not source.stem.endswith('_mac'):
            (gen / 'src' / '__'.join(source.relative_to(REPO).parts)).symlink_to(source)
    includes = [path(word[2:]) for word in words if word.startswith('-I')] + list(dict.fromkeys(source.parent for source in sources))
    flags = ' '.join(f'-framework {name}' for name in frameworks)
    return ['HEADER_SEARCH_PATHS = $(inherited) ' + ' '.join(f'"{folder}"' for folder in includes),
            'OTHER_CFLAGS = $(inherited) ' + ' '.join(word for word in words if word.startswith('-D')),
            f'DM_FRAMEWORKS = {flags}',
            f'DM_FRAMEWORKS[sdk=iphonesimulator*] = {flags.replace(" -framework MetalFX", "")}']   # (the Simulator's SDK has none)


def pages(size: int) -> int:
    return size + PAGE - 1 & ~(PAGE - 1)


def embedded(name: str, product: Path) -> list[str]:
    """Assembly that puts a module's image into the executable, as iOS runs no other code: the original text and the patch area in __TEXT, the only
    segment that may be executable, the writable part between them in one of its own. The loader maps the three back side by side"""
    header = dict(line[2:].split('\t') for line in (product / f'{name}.fixups.tsv').read_text().splitlines())
    text, patches = pages(int(header['TEXT_END'], 16)), int(header['PATCH_OFF'], 16)
    image = product / f'{name}.patched.bin'
    size = image.stat().st_size
    if patches % PAGE or not text <= int(header['KEY_PAGE_OFF'], 16) < patches:
        raise Problem(f'{image}: the key page is not in the writable part')
    lines: list[str] = []
    sections = ((f'__TEXT,__dm{name}x0', 0, text), (f'__DM{name}W,__img', text, patches), (f'__TEXT,__dm{name}x1', patches, size))
    for section, begin, end in sections:
        included = f'.incbin "{image}", {begin:#x}, {end - begin:#x}'
        lines += [f'.section {section}', '.p2align 14', included, f'.space {pages(end) - end:#x}']
    return lines


def write_names(folder: Path, title: str, languages: list[str]) -> None:
    """The title the home screen shows, per language and in English, which iOS falls back to. The bundle's own name is the game's id: tools that sign
    an app make its App ID from that name and take ASCII only"""
    literal = title.replace('\\', '\\\\').replace('"', '\\"')
    for language in dict.fromkeys([*languages, 'en']):
        strings = folder / f'{language}.lproj/InfoPlist.strings'
        strings.parent.mkdir(parents=True)
        strings.write_text(f'"CFBundleDisplayName" = "{literal}";\n')


def write_icon(folder: Path, icon: Path) -> None:
    info = {'version': 1, 'author': 'xcode'}
    icons = folder / 'AppIcon.appiconset'
    icons.mkdir(parents=True)
    (folder / 'Contents.json').write_text(json.dumps({'info': info}))
    images: list[dict[str, str]] = []
    if icon.is_file():
        shutil.copyfile(icon, icons / 'AppIcon1024.png')
        images.append({'filename': 'AppIcon1024.png', 'idiom': 'universal', 'platform': 'ios', 'size': '1024x1024'})
    (icons / 'Contents.json').write_text(json.dumps({'images': images, 'info': info}))


def variant(spec: str, languages: list[str], *, free_team: bool) -> str:
    """project.yml with the languages iOS offers for the app, and without what a free team cannot sign"""
    name = '        CFBundleDisplayName:'
    if spec.count(name) != 1:
        raise Problem('ios/project.yml: no CFBundleDisplayName to put the languages beside')
    spec = spec.replace(name, f'        CFBundleLocalizations: [{", ".join(languages)}]\n{name}')
    if free_team:   # it does sign the increased memory limit
        lines = spec.splitlines(keepends=True)
        kept = [line for line in lines if not line.strip().startswith(tuple(f'com.apple.developer.{name}:' for name in FREE_TEAMS_CANNOT_SIGN))]
        if len(lines) - len(kept) != len(FREE_TEAMS_CANNOT_SIGN):
            raise Problem('ios/project.yml: not the entitlements ios/tools/bundle.py leaves out for a free team')
        spec = ''.join(kept)
    return spec


def generate_project(ios: Path, spec: str) -> None:
    path = ios / 'project.generated.yml'   # beside project.yml, as xcodegen reads its paths from there
    path.write_text(spec)
    try:
        subprocess.run(['xcodegen', 'generate', '-q', '--spec', path.name], cwd=ios, check=True)
    finally:
        path.unlink()
