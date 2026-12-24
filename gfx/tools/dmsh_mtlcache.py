"""Compiled shader libraries by the Metal source they were made from (dmsh_build.py): a change that leaves a shader's MSL as it was costs no compile.

A library's name is the SHA-256 of the compile command, the compiler and the source; the compiler is deterministic, so using it again is safe.
Not part of the chain version: the cache changes no output. (Layout after seedds/nxnative's dmsh_mtlcache.py, MIT.)"""
import collections
import ctypes
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import threading
from collections.abc import Callable
from pathlib import Path

Compile = Callable[[str, str, str], None]   # source, a place for the .air, library
_clonefile = ctypes.CDLL(None).clonefile


def clone(source: str, target: str) -> None:
    """A copy that shares its blocks with the original (APFS), put in place whole"""
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    part = f'{target}.{os.getpid()}-{threading.get_ident()}'
    if _clonefile(os.fsencode(source), os.fsencode(part), 0):
        shutil.copyfile(source, part)
    Path(part).replace(target)


def compiler_identity(sdk: str) -> str:
    def ask(*words: str) -> str:
        return subprocess.run(['xcrun', '-sdk', sdk, *words], capture_output=True, text=True, check=False).stdout

    versions = ask('metal', '--version') + ask('metallib', '--version')
    versions = re.sub(r'(?m)^InstalledDir:.*\n?', '', versions)   # (that path changes from mount to mount)
    return versions + ask('--show-sdk-version') + ask('--show-sdk-build-version')


class Cache:
    def __init__(self, root: str, targets: dict[str, tuple[str, str, Compile]], work: str) -> None:
        """targets: name: (SDK, the compile command as recorded in the reflection, the compile); work: a folder for .air files"""
        self.root, self.work = Path(root), work
        self.compilers = {name: compiler for name, (_, _, compiler) in targets.items()}
        self.identities = {name: hashlib.sha256(b'\0'.join((b'dmsh_mtlcache 1', record.encode(), compiler_identity(sdk).encode()))).digest()
                           for name, (sdk, record, _) in targets.items()}
        self.counts: collections.Counter[str] = collections.Counter()
        self.lock = threading.Lock()

    def compile(self, target: str, source: str, library: str) -> None:
        digest = hashlib.sha256(self.identities[target] + b'\0' + Path(source).read_bytes()).hexdigest()
        kept = self.root / target / digest[:2] / f'{digest}.metallib'
        known = kept.exists()
        if known:
            clone(str(kept), library)
        else:
            with tempfile.TemporaryDirectory(dir=self.work) as folder:
                made = f'{folder}/x.metallib'
                self.compilers[target](source, f'{folder}/x.air', made)
                clone(made, library)
            clone(library, str(kept))
        with self.lock:
            self.counts[f'{target} {"reused" if known else "compiled"}'] += 1

    def fill(self, _mac: str, _ios: str | None = None) -> list[str]:
        """dmsh_build.py offers the folders of earlier chains, whose libraries are in the cache already; the call can go at the next chain change"""
        return []

    def summary(self) -> str:
        return 'Metal cache: ' + ', '.join(f'{count} {what}' for what, count in sorted(self.counts.items()))
