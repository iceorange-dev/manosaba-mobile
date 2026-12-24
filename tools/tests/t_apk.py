"""android/tools/apk.py read back by a reader of this test's own: the ZIP and its alignment, the binary manifest, and signature scheme v2 as
source.android.com describes it. Whether a phone installs it only a phone can say."""
import hashlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from collections.abc import Iterator
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent / 'android/tools'))

import apk
from apk import Element, Entry


def strings_of(pool: bytes) -> list[str]:
    count, _, _, start = struct.unpack_from('<4I', pool, 8)
    offsets = struct.unpack_from(f'<{count}I', pool, 28)
    sizes = [struct.unpack_from('<H', pool, start + offset)[0] for offset in offsets]
    return [pool[start + offset + 2:start + offset + 2 + 2 * size].decode('utf-16-le') for offset, size in zip(offsets, sizes, strict=True)]


def elements(data: bytes) -> Iterator[tuple[str, dict[str, object], list[int]]]:
    """Each element's tag, attributes and their resource IDs in the file's order"""
    at, strings, ids = 8, list[str](), tuple[int, ...]()
    while at < len(data):
        kind, header, size = struct.unpack_from('<HHI', data, at)
        if kind == 0x0001:
            strings = strings_of(data[at:at + size])
        elif kind == 0x0180:
            ids = struct.unpack_from(f'<{(size - header) // 4}I', data, at + header)
        elif kind == 0x0102:
            tag, count = struct.unpack_from('<I4xH', data, at + header + 4)
            rows = [struct.unpack_from('<4xII3xBI', data, at + header + 20 + 20 * i) for i in range(count)]
            attributes: dict[str, object] = {strings[name]: strings[value] if type_ == 3 else value for name, _, type_, value in rows}
            yield strings[tag], attributes, [ids[name] if name < len(ids) else apk.NONE for name, *_ in rows]
        at += size


def split(data: bytes) -> list[bytes]:
    """Parts behind their lengths"""
    parts, at = list[bytes](), 0
    while at < len(data):
        size = struct.unpack_from('<I', data, at)[0]
        parts.append(data[at + 4:at + 4 + size])
        at += 4 + size
    return parts


def signature_holds(data: bytes, folder: Path) -> bool:
    end = data.rfind(b'PK\x05\x06')
    directory = struct.unpack_from('<I', data, end + 16)[0]
    start = directory - struct.unpack_from('<Q', data, directory - 24)[0] - 8
    signer = split(split(data[start + 20:directory - 24])[0])[0]
    signed, signatures, key = split(signer)
    digests, certificates, _ = split(signed)
    record = data[end:end + 16] + struct.pack('<I', start) + data[end + 20:]
    pieces = [part[at:at + (1 << 20)] for part in (data[:start], data[directory:end], record) for at in range(0, len(part), 1 << 20)]
    hashes = b''.join(hashlib.sha256(b'\xa5' + struct.pack('<I', len(piece)) + piece).digest() for piece in pieces)
    digest = hashlib.sha256(b'\x5a' + struct.pack('<I', len(pieces)) + hashes).digest()
    parts = {'key': key, 'signature': split(split(signatures)[0][4:])[0], 'signed': signed, 'certificate': split(certificates)[0]}
    for name, content in parts.items():
        (folder / name).write_bytes(content)

    def openssl(command: str) -> bytes:
        return subprocess.run(['openssl', *command.split()], cwd=folder, capture_output=True, check=False).stdout

    verified = b'Verified OK' in openssl('dgst -sha256 -verify key -keyform DER -signature signature signed')
    certified = openssl('x509 -inform DER -in certificate -pubkey -noout') == openssl('pkey -pubin -inform DER -in key')
    return split(split(digests)[0][4:])[0] == digest and verified and certified


class Apk(unittest.TestCase):
    def test_apk(self) -> None:
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (folder / 'data/a b').mkdir(parents=True)
        (folder / 'data/a b/c').write_bytes(b'12345')
        (folder / 'data/z').write_bytes(b'')
        (folder / 'lib').write_bytes(bytes(range(256)) * 9000)   # more than one piece of the digest
        entries = [Entry('AndroidManifest.xml', b'x'), Entry('lib/l.so', folder / 'lib', align=16384), *apk.data_entries('romfs', folder / 'data')]
        signer = apk.signer(folder / 'keys/key.pem')
        first, second = folder / 'first.apk', folder / 'second.apk'
        for target in (first, second):
            apk.write(target, entries, signer)
        data = first.read_bytes()
        self.assertEqual(data, second.read_bytes())
        self.assertEqual((folder / 'keys/key.pem').stat().st_mode & 0o777, 0o600)
        with zipfile.ZipFile(first) as archive:
            self.assertIsNone(archive.testzip())
            self.assertEqual(archive.read('assets/romfs.idx'), b'5\ta b/c\n0\tz\n')
            for name, align in (('lib/l.so', 16384), ('assets/romfs/a b/c', 4)):
                entry = archive.getinfo(name)
                begin = entry.header_offset + 30 + sum(struct.unpack_from('<HH', data, entry.header_offset + 26))
                self.assertEqual((entry.compress_type, begin % align), (zipfile.ZIP_STORED, 0))
        self.assertTrue(signature_holds(data, folder))
        self.assertFalse(signature_holds(data[:20000] + b'!' + data[20001:], folder))

    def test_manifest(self) -> None:
        root = Element('manifest', {'package': 'org.example', 'versionCode': 7}, (
            Element('application', {'debuggable': False, 'label': '魔女', 'icon': apk.Reference(apk.ICON), 'hasCode': True}),))
        found = list(elements(apk.BinaryXml(root).file()))
        self.assertEqual([(tag, attributes) for tag, attributes, _ in found], [
            ('manifest', {'versionCode': 7, 'package': 'org.example'}),
            ('application', {'label': '魔女', 'icon': apk.ICON, 'hasCode': apk.NONE, 'debuggable': 0})])
        self.assertEqual([ids for _, _, ids in found], [[0x0101021b, apk.NONE], [0x01010001, 0x01010002, 0x0101000c, 0x0101000f]])


if __name__ == '__main__':
    unittest.main()
