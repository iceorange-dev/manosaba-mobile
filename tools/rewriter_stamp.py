#!/usr/bin/env python3
"""Prints the rewriter's stamp for a game's rules: rewriter_stamp.py [rules.py]

The first 16 hex digits of the SHA-256 of the rewriter's sources and the rules. Every product carries it and every host is compiled with it, so the
loader can say that a product was made by another rewriter (tools/build_product.sh makes it again)."""
import hashlib
import sys
from pathlib import Path

SOURCES = ('patch_nso.py', 'nso.py', 'a64.py')


def stamp(rules: Path | None) -> str:
    digest = hashlib.sha256()
    for path in [Path(__file__).resolve().parent / name for name in SOURCES] + ([rules] if rules else []):
        digest.update(path.read_bytes())
    return digest.hexdigest()[:16]


if __name__ == '__main__':
    print(stamp(Path(sys.argv[1]) if len(sys.argv) > 1 else None))
