#!/usr/bin/env python3
"""Writes and signs the Android app's APK with Python and the openssl command alone; android/Makefile calls it (--help lists the parts).

The app is a NativeActivity: its library lies in the APK stored at a 16 KB boundary, so that the system maps it from there; its assets are the
rewritten modules with their tables, the shader bundle and, for the owner's own devices, the game's data (--data NAME=FOLDER: the files as they
are, and NAME.idx with each one's size and path, from which android/data_apk.c copies them out). The same inputs give the same bytes.
Signed by APK Signature Scheme v2 (source.android.com). The key is made on first use and must be kept: an APK signed by another one installs only
after the app is removed, and its saves with it. (After shirai91/nx2android's mkapk.py, MIT.)"""
import argparse
import hashlib
import struct
import subprocess
import zlib
from collections.abc import Callable, Iterable, Iterator
from dataclasses import dataclass, field
from pathlib import Path
from typing import BinaryIO, Self, assert_never

ANDROID = 'http://schemas.android.com/apk/res/android'
ATTRIBUTES = {   # the resource IDs of the android: attributes (AOSP core/res/res/values/public-final.xml)
    'label': 0x01010001, 'icon': 0x01010002, 'name': 0x01010003, 'hasCode': 0x0101000c, 'debuggable': 0x0101000f, 'exported': 0x01010010,
    'launchMode': 0x0101001d, 'screenOrientation': 0x0101001e, 'configChanges': 0x0101001f, 'value': 0x01010024, 'minSdkVersion': 0x0101020c,
    'versionCode': 0x0101021b, 'versionName': 0x0101021c, 'targetSdkVersion': 0x01010270, 'allowBackup': 0x01010280,
    'extractNativeLibs': 0x010104ea, 'resizeableActivity': 0x010104f6, 'appCategory': 0x01010545}
EVERY_CHANGE = 0x5000FFFF   # configChanges: a change of language, font or screen left out here would end the activity, and the game with it
SENSOR_LANDSCAPE, SINGLE_TASK, CATEGORY_GAME, SDK = 6, 2, 0, 35
ICON, ICON_PATH = 0x7F010000, 'res/drawable-nodpi-v4/icon.png'   # package 0x7f, type 1 (drawable), entry 0
NONE = 0xFFFFFFFF
MIB = 1 << 20
DATE = (2026 - 1980) << 9 | 1 << 5 | 1
RSA_SHA256, V2_BLOCK = 0x0103, 0x7109871A


@dataclass(frozen=True)
class Hex:
    value: int


@dataclass(frozen=True)
class Reference:
    resource: int


Value = str | bool | int | Hex | Reference


@dataclass(frozen=True)
class Element:
    tag: str
    attributes: dict[str, Value] = field(default_factory=dict[str, Value])   # android: ones but for "package"
    children: tuple[Self, ...] = ()

    def walk(self) -> Iterator[Self]:
        yield self
        for child in self.children:
            yield from child.walk()


@dataclass(frozen=True)
class Entry:
    name: str
    source: bytes | Path
    align: int = 0   # stored with its data at a multiple of this; 0: deflated


def manifest(options: argparse.Namespace) -> Element:
    def main_intent(kind: str, name: str) -> Element:
        return Element(kind, {'name': f'android.intent.{kind}.{name}'})

    activity = Element('activity', {
        'name': 'android.app.NativeActivity', 'exported': True, 'launchMode': SINGLE_TASK, 'screenOrientation': SENSOR_LANDSCAPE,
        'configChanges': Hex(EVERY_CHANGE), 'resizeableActivity': False}, (
            Element('meta-data', {'name': 'android.app.lib_name', 'value': 'dmhost'}),
            Element('intent-filter', {}, (main_intent('action', 'MAIN'), main_intent('category', 'LAUNCHER')))))
    application = Element('application', {
        'label': options.label, 'icon': Reference(ICON), 'hasCode': True, 'debuggable': not options.release, 'allowBackup': False,
        'extractNativeLibs': False, 'appCategory': CATEGORY_GAME}, (activity,))
    return Element('manifest', {'package': options.package, 'versionCode': options.version_code, 'versionName': options.version_name}, (
        Element('uses-sdk', {'minSdkVersion': SDK, 'targetSdkVersion': SDK}), application))


def chunk(kind: int, header: bytes, body: bytes = b'') -> bytes:
    """A piece of a binary resource file (AOSP ResourceTypes.h)"""
    return struct.pack('<HHI', kind, 8 + len(header), 8 + len(header) + len(body)) + header + body


def string_pool(strings: list[str]) -> bytes:
    offsets, data = b'', b''
    for text in strings:
        offsets += struct.pack('<I', len(data))
        encoded = text.encode('utf-16-le')
        data += struct.pack('<H', len(encoded) // 2) + encoded + b'\0\0'
    data += bytes(-len(data) % 4)
    return chunk(0x0001, struct.pack('<IIIII', len(strings), 0, 0, 28 + len(offsets), 0), offsets + data)


class BinaryXml:
    """The attribute names with resource IDs come first among the strings, in the order of the resource map"""

    def __init__(self, root: Element) -> None:
        self.names = sorted({name for element in root.walk() for name in element.attributes if name in ATTRIBUTES}, key=ATTRIBUTES.__getitem__)
        self.strings = list(self.names)
        self.line = 1
        namespace = struct.pack('<II', self.string('android'), self.string(ANDROID))
        body = self.element(root)
        self.nodes = self.node(0x0100, namespace, 1) + body + self.node(0x0101, namespace, self.line)

    def string(self, text: str) -> int:
        if text not in self.strings:
            self.strings.append(text)
        return self.strings.index(text)

    @staticmethod
    def node(kind: int, body: bytes, line: int) -> bytes:
        return chunk(kind, struct.pack('<II', line, NONE), body)

    def attribute(self, name: str, value: Value) -> bytes:
        text = NONE
        match value:
            case bool():
                kind, data = 0x12, NONE if value else 0
            case int():
                kind, data = 0x10, value
            case Hex(data):
                kind = 0x11
            case Reference(data):
                kind = 0x01
            case str():
                text = self.string(value)
                kind, data = 0x03, text
            case _:
                assert_never(value)
        namespace = self.string(ANDROID) if name in ATTRIBUTES else NONE
        return struct.pack('<IIIHBBI', namespace, self.string(name), text, 8, 0, kind, data)

    def element(self, element: Element) -> bytes:
        encoded = {name: self.attribute(name, value) for name, value in element.attributes.items()}
        ordered = sorted(encoded, key=lambda name: ATTRIBUTES.get(name, NONE))   # by ascending ID, as the system searches them
        tag = self.string(element.tag)
        begin = struct.pack('<IIHHHHHH', NONE, tag, 20, 20, len(ordered), 0, 0, 0) + b''.join(encoded[name] for name in ordered)
        out = self.node(0x0102, begin, self.line)
        self.line += 1
        out += b''.join(self.element(child) for child in element.children) + self.node(0x0103, struct.pack('<II', NONE, tag), self.line)
        self.line += 1
        return out

    def file(self) -> bytes:
        resource_map = chunk(0x0180, b'', b''.join(struct.pack('<I', ATTRIBUTES[name]) for name in self.names))
        return chunk(0x0003, b'', string_pool(self.strings) + resource_map + self.nodes)


def icon_table(package: str) -> bytes:
    """resources.arsc with one resource, drawable/icon, for no density in particular"""
    config = struct.pack('<I8xBBH8xHH36x', 64, 0, 0, 0xFFFF, 4, 0)
    specification = chunk(0x0202, struct.pack('<BBHI', 1, 0, 0, 1), struct.pack('<I', 0x0100))
    entry = struct.pack('<IHHIHBBI', 0, 8, 0, 0, 8, 0, 0x03, 0)   # its offset, the entry, its value: string 0
    type_ = chunk(0x0201, struct.pack('<BBHII', 1, 0, 0, 1, 88) + config, entry)
    types, keys = string_pool(['drawable']), string_pool(['icon'])
    head = struct.pack('<I256sIIIII', 0x7F, package.encode('utf-16-le'), 288, 1, 288 + len(types), 1, 0)
    return chunk(0x0002, struct.pack('<I', 1), string_pool([ICON_PATH]) + chunk(0x0200, head, types + keys + specification + type_))


def pieces(source: bytes | Path) -> Iterator[bytes]:
    if isinstance(source, bytes):
        yield source
        return
    with source.open('rb') as file:
        while piece := file.read(MIB):
            yield piece


def write_entry(out: BinaryIO, entry: Entry) -> bytes:
    """Writes an entry and returns its row of the central directory. A stored file goes through in pieces: the game's data is gigabytes"""
    checksum = size = 0
    for piece in pieces(entry.source):
        checksum, size = zlib.crc32(piece, checksum), size + len(piece)
    content: Iterable[bytes] = pieces(entry.source)
    method, version, stored = 0, 10, size
    if not entry.align:
        deflate = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = deflate.compress(b''.join(content)) + deflate.flush()
        content, method, version, stored = [packed], 8, 20, len(packed)
    name, offset = entry.name.encode(), out.tell()
    padding = -(offset + 30 + len(name)) % (entry.align or 1)
    if 0 < padding < 4:   # an extra field is four bytes at least
        padding += entry.align
    extra = struct.pack('<HH', 0xD935, padding - 4) + bytes(padding - 4) if padding else b''   # (the field zipalign writes)
    facts = struct.pack('<HHHHIIIH', 0, method, 0, DATE, checksum, stored, size, len(name))
    out.write(struct.pack('<IH', 0x04034B50, version) + facts + struct.pack('<H', len(extra)) + name + extra)
    for piece in content:
        out.write(piece)
    return struct.pack('<IHH', 0x02014B50, version, version) + facts + struct.pack('<HHHHII', 0, 0, 0, 0, 0, offset) + name


def prefixed(*parts: bytes) -> bytes:
    """Each part behind its length"""
    return b''.join(struct.pack('<I', len(part)) + part for part in parts)


def digest(sections: Iterable[Iterable[bytes]]) -> bytes:
    """The signature scheme's: over the digests of pieces of 1 MiB of each section"""
    found = [hashlib.sha256(b'\xa5' + struct.pack('<I', len(piece)) + piece).digest() for section in sections for piece in section]
    return hashlib.sha256(b'\x5a' + struct.pack('<I', len(found)) + b''.join(found)).digest()


@dataclass(frozen=True)
class Signer:
    sign: Callable[[bytes], bytes]
    certificate: bytes
    public_key: bytes

    def block(self, signed_digest: bytes) -> bytes:
        algorithm = struct.pack('<I', RSA_SHA256)
        signed = prefixed(prefixed(algorithm + prefixed(signed_digest)), prefixed(self.certificate), b'')
        signer = prefixed(signed, prefixed(algorithm + prefixed(self.sign(signed))), self.public_key)
        pair = struct.pack('<I', V2_BLOCK) + prefixed(prefixed(signer))
        size = struct.pack('<Q', 8 + len(pair) + 24)
        return size + struct.pack('<Q', len(pair)) + pair + size + b'APK Sig Block 42'


def openssl(*arguments: str, data: bytes = b'') -> bytes:
    return subprocess.run(['openssl', *arguments], input=data, stdout=subprocess.PIPE, check=True).stdout


def signer(key: Path) -> Signer:
    certificate = key.with_name(f'{key.name}.crt.der')
    if not key.exists():
        key.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        key.touch(mode=0o600)
        openssl('genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048', '-out', str(key))
        print(f'apk: a new signing key, {key}: keep it')
    if not certificate.exists():
        openssl('req', '-new', '-x509', '-key', str(key), '-sha256', '-days', '10000', '-subj', '/CN=dm android', '-outform', 'DER',
                '-out', str(certificate))
    return Signer(lambda data: openssl('dgst', '-sha256', '-sign', str(key), data=data), certificate.read_bytes(),
                  openssl('pkey', '-in', str(key), '-pubout', '-outform', 'DER'))


def write(target: Path, entries: list[Entry], signed_by: Signer) -> None:
    with target.open('w+b') as out:
        directory = b''.join([write_entry(out, entry) for entry in entries])
        end = out.tell()
        if end + len(directory) >= 1 << 32:
            raise ValueError('an APK of 4 GB or more')
        record = struct.pack('<IHHHHI', 0x06054B50, 0, 0, len(entries), len(entries), len(directory))
        out.seek(0)
        content = (out.read(min(MIB, end - at)) for at in range(0, end, MIB))
        parts = [directory[at:at + MIB] for at in range(0, len(directory), MIB)]
        # The digest takes the directory to be where the signing block goes
        block = signed_by.block(digest([content, parts, [record + struct.pack('<IH', end, 0)]]))
        out.seek(end)
        out.write(block + directory + record + struct.pack('<IH', end + len(block), 0))


def data_entries(name: str, folder: Path) -> list[Entry]:
    files = sorted((str(path.relative_to(folder)), path) for path in folder.rglob('*', recurse_symlinks=True) if path.is_file())
    index = ''.join(f'{path.stat().st_size}\t{file}\n' for file, path in files)
    return [Entry(f'assets/{name}.idx', index.encode()), *(Entry(f'assets/{name}/{file}', path, align=4) for file, path in files)]


def entries_of(options: argparse.Namespace) -> list[Entry]:
    tables = [f'{module}.{kind}.tsv' for module in options.modules.split() for kind in ('fixups', 'gates')]
    product = [*(f'{module}.patched.bin' for module in options.modules.split()), *tables]
    entries = [Entry('AndroidManifest.xml', BinaryXml(manifest(options)).file()), Entry('classes.dex', options.dex),
               Entry('resources.arsc', icon_table(options.package), align=4), Entry(ICON_PATH, options.icon, align=4),
               Entry('lib/arm64-v8a/libdmhost.so', options.lib, align=16384)]
    for name, _, path in (asset.partition('=') for asset in options.asset):
        entries.append(Entry(f'assets/{name}', Path(path)))
    entries += [Entry(f'assets/product/{name}', options.product / name) for name in product]
    for name, _, folder in (data.partition('=') for data in options.data):
        entries += data_entries(name, Path(folder))
    return entries


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ('lib', 'dex', 'icon', 'product', 'out'):
        parser.add_argument(f'--{name}', type=Path, required=True)
    for name in ('package', 'label', 'modules', 'version-name'):
        parser.add_argument(f'--{name}', required=True)
    parser.add_argument('--version-code', type=int, required=True)
    parser.add_argument('--asset', action='append', default=[], metavar='NAME=FILE')
    parser.add_argument('--data', action='append', default=[], metavar='NAME=FOLDER')
    parser.add_argument('--key', type=Path, default=Path.home() / '.config/dm-android/apk-key.pem')
    parser.add_argument('--release', action='store_true', help='not debuggable')
    options = parser.parse_args()
    part = options.out.with_name(f'{options.out.name}.part')
    write(part, entries_of(options), signer(options.key))
    part.replace(options.out)
    print(f'apk: {options.out}, {options.out.stat().st_size / 1e6:.1f} MB')


if __name__ == '__main__':
    main()
