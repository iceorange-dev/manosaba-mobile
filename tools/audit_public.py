#!/usr/bin/env python3
"""Checks what git would publish, as the repository is public: audit_public.py [--history] [--repo <folder>]   (exit 1 with findings)

Every file of the index (with --history also every file any commit held) is refused when its path or its first bytes say game data, keys, a console
backup, a program, media or an archive; when it holds a key or a token; when it is binary, over 3 MiB, a link or a submodule. A finding names the
file and the rule, never the value. (The idea is from bayonetta3-mobile, MIT.)"""
import argparse
import re
import subprocess
import sys
from collections.abc import Iterator
from pathlib import Path, PurePosixPath

PRIVATE_FOLDERS = {'keys', 'dump', 'work', 'extracted', 'analysis', 'romfs', 'exefs'}
PRIVATE_NAME = re.compile(r'(?i)(sd_backup_.*|.*\.keys|prodinfo.*|biskey.*|\.env(?!\.example$).*)')
PRIVATE_KINDS = set('nsp nsz xci xcz nca ncz tik cert nso nro npdm pfs0 hfs0 bin img sav zs zst sarc pack bfres bntx bnsh byml bars bfstm bwav '
                    'metallib air ipa apk o a dylib so dll exe p12 pfx pem key cer mobileprovision provisionprofile mp4 webm mov wav mp3 ogg opus '
                    'zip 7z rar gz xz png jpg jpeg log'.split())
MAGIC = (b'PFS0', b'HFS0', b'NSO0', b'NRO0', b'PK\x03\x04', b'\x28\xb5\x2f\xfd', b'\x1f\x8b', b'7z\xbc\xaf\x27\x1c', b'Rar!',
         b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\x7fELF', b'MZ', b'BNTX', b'BNSH', b'FRES', b'SARC', b'Yaz0', b'MTLB')
SECRETS = [re.compile(pattern) for pattern in (
    rb'(?im)^\s*[a-z0-9_]*(?:key|kek|seed)[a-z0-9_]*\s*=\s*[0-9a-f]{32,}\s*$',   # a line of prod.keys
    rb'(?im)^\s*[0-9a-f]{32}\s*=\s*[0-9a-f]{32}\s*$',                              # a line of title.keys
    rb'-----BEGIN (?:RSA |EC |OPENSSH |DSA |ENCRYPTED )?PRIVATE KEY-----',
    rb'\bgh[pousr]_[A-Za-z0-9]{30,}\b', rb'\bgithub_pat_[A-Za-z0-9_]{50,}\b', rb'\bAKIA[0-9A-Z]{16}\b')]
MOST = 3 << 20


def path_problem(path: str) -> str | None:
    name = PurePosixPath(path)
    if PRIVATE_FOLDERS & {part.lower() for part in name.parts[:-1]}:
        return 'a private folder (game data, keys, workspace)'
    if PRIVATE_NAME.fullmatch(name.name):
        return 'a private file name (keys, console backup, local environment)'
    if name.suffix.lower().removeprefix('.') in PRIVATE_KINDS:
        return f'a file type never published ({name.suffix})'
    return None


def content_problem(data: bytes) -> str | None:
    if data.startswith(MAGIC) or data[0x200:0x204] in (b'NCA2', b'NCA3'):
        return 'starts like a game container, a program or an archive'
    if any(secret.search(data) for secret in SECRETS):
        return 'a key or token pattern (value not shown)'
    if b'\0' in data or len(data) > MOST:
        return 'binary content, or over 3 MiB'
    try:
        data.decode()
    except UnicodeDecodeError:
        return 'binary content (not UTF-8)'
    return None


class Repository:
    def __init__(self, folder: Path) -> None:
        self.folder = folder

    def git(self, *arguments: str, data: bytes = b'') -> bytes:
        return subprocess.run(['git', '-C', str(self.folder), *arguments], input=data, capture_output=True, check=True).stdout

    def index(self) -> Iterator[tuple[str, str, str]]:
        """Mode, object and path of each file"""
        for row in self.git('ls-files', '--stage', '-z').decode(errors='replace').split('\0')[:-1]:
            facts, _, path = row.partition('\t')
            mode, blob, _ = facts.split()
            yield mode, blob, path

    def history(self) -> Iterator[tuple[str, str]]:
        for row in self.git('rev-list', '--objects', '--all').decode(errors='replace').splitlines():
            blob, _, path = row.partition(' ')
            if path:
                yield blob, path

    def contents(self, blobs: list[str]) -> Iterator[bytes | None]:
        """Each object's content, None for a folder"""
        out, at = self.git('cat-file', '--batch', data=''.join(f'{blob}\n' for blob in blobs).encode()), 0
        for _ in blobs:
            end = out.index(b'\n', at)
            _, kind, size = out[at:end].split()
            at = end + 2 + int(size)
            yield out[end + 1:at - 1] if kind == b'blob' else None


def audit(repository: Repository, *, history: bool) -> tuple[set[tuple[str, str]], int]:
    """Findings (path, rule), and how many files were read"""
    index = list(repository.index())
    found = {(path, 'a link, a submodule or an unmerged file') for mode, _, path in index if mode not in ('100644', '100755')}
    files = sorted({(blob, path) for mode, blob, path in index if mode != '160000'} | set(repository.history() if history else ()))
    for (_, path), data in zip(files, repository.contents([blob for blob, _ in files]), strict=True):
        if data is not None and (problem := path_problem(path) or content_problem(data)):
            found.add((path, problem))
    return found, len(files)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--history', action='store_true')
    parser.add_argument('--repo', type=Path, default=Path())
    options = parser.parse_args()
    found, count = audit(Repository(options.repo), history=options.history)
    for path, problem in sorted(found):
        print(f'[red] refused: {path}: {problem}')
    print(f'public-content audit: {count} files, {len(found)} refused')
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
