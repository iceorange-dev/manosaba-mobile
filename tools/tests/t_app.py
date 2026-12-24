"""The iOS helper (ios/tools): Gen's assembly, names and spec; the shaders packed; signing; the phone and what is copied to it; the lifecycle log."""
import datetime
import hashlib
import json
import plistlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
sys.path.extend(str(REPO / folder) for folder in ('ios/tools', 'tools', 'gfx/tools'))

import bundle
import lifecycle
import phone
import shaders
import signing
from phone import Device
from problem import Problem
from signing import MEMORY_LIMIT, Profile, Team, XcodePreferences, XcodeTeam

NOW = datetime.datetime(2026, 11, 9, 12, tzinfo=datetime.UTC)


def profile(days: float, app: str = 'T.b', *, develop: bool = True, devices: tuple[str, ...] = ('U1',)) -> Profile:
    return Profile(Entitlements={'application-identifier': app, 'get-task-allow': develop, MEMORY_LIMIT: True},
                   ExpirationDate=NOW + datetime.timedelta(days=days), ProvisionedDevices=list(devices), DeveloperCertificates=[b'certificate'])


def device(name: str, transport: str = 'wired', *, paired: bool = True, developer: bool = True, real: bool = True) -> Device:
    return Device(identifier=name, hardwareProperties={'udid': f'U{name}', 'reality': 'physical' if real else 'simulated', 'platform': 'iOS'},
                  connectionProperties={'transportType': transport, 'tunnelState': 'connected', 'pairingState': 'paired' if paired else 'unpaired'},
                  deviceProperties={'developerModeStatus': 'enabled' if developer else 'disabled'})


class Folder(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))


class Bundle(Folder):
    def test_embedded(self) -> None:
        (self.folder / 'm.patched.bin').write_bytes(bytes(0x14400))
        layout = '# PATCH_OFF\t0x10000\n# KEY_PAGE_OFF\t{}\n# TEXT_END\t0x2000\n'
        (self.folder / 'm.fixups.tsv').write_text(layout.format('0x8000'))
        lines = bundle.embedded('m', self.folder)
        parts = [line.partition(', ')[2] for line in lines if line.startswith('.incbin')]
        self.assertEqual(parts, ['0x0, 0x4000', '0x4000, 0xc000', '0x10000, 0x4400'])
        self.assertEqual(lines[-1], '.space 0x3c00')
        (self.folder / 'm.fixups.tsv').write_text(layout.format('0x10000'))
        self.assertRaises(Problem, bundle.embedded, 'm', self.folder)

    def test_names(self) -> None:
        title = 'A "quoted" \\ 魔女'
        bundle.write_names(self.folder, title, ['zh-Hans', 'zh-Hant'])
        for language in ('en', 'zh-Hans', 'zh-Hant'):
            path = self.folder / f'{language}.lproj/InfoPlist.strings'
            read = subprocess.run(['plutil', '-convert', 'json', '-o', '-', str(path)], capture_output=True, check=True).stdout
            self.assertEqual(json.loads(read), {'CFBundleDisplayName': title})

    def test_spec(self) -> None:
        spec = (REPO / 'ios/project.yml').read_text()
        paid, free = (bundle.variant(spec, ['zh-Hans', 'zh-Hant'], free_team=team) for team in (False, True))
        self.assertIn('CFBundleLocalizations: [zh-Hans, zh-Hant]\n', paid)
        self.assertEqual(len(paid.splitlines()) - len(free.splitlines()), 5)
        self.assertIn(MEMORY_LIMIT, free)
        self.assertRaises(Problem, bundle.variant, 'name: x\n', ['en'], free_team=False)


class Shaders(Folder):
    def test_pack(self) -> None:
        source, target = self.folder / 'b-x', self.folder / 'app/b-x'
        source.mkdir()
        for key, library in (('a', b'same'), ('b', b'other'), ('c', b'same'), ('d', b"another game's")):
            (source / f'{key}_b.metallib').write_bytes(library)
            (source / f'{key}_b.json').write_text(key)
        shaders.pack(['a', 'b', 'c'], source, target)
        packed = sorted(path.name for path in target.iterdir())
        self.assertEqual(packed, ['a_b.json', 'a_b.metallib', 'b_b.json', 'b_b.metallib', 'c_b.json', 'twins.tsv'])
        self.assertEqual((target / 'twins.tsv').read_text(), 'c_b.metallib\ta_b.metallib\n')
        with self.assertRaisesRegex(Problem, 'e_b'):
            shaders.pack(['a', 'e'], source, self.folder / 'second')

    def test_simulator(self) -> None:
        flags = shaders.simulator_flags(['-sdk', 'iphoneos', '-mios-version-min=18.0'])
        self.assertEqual(flags, ['-sdk', 'iphonesimulator', '-mios-simulator-version-min=18.0'])


class Signing(Folder):
    def test_team(self) -> None:
        free, paid = XcodeTeam(teamID='F', isFreeProvisioningTeam=True), XcodeTeam(teamID='P', isFreeProvisioningTeam=False)
        self.assertEqual(signing.pick_team(XcodePreferences(IDEProvisioningTeamByIdentifier={'a': [free, paid]})), Team('P', free=False))
        self.assertEqual(signing.pick_team(XcodePreferences(IDEProvisioningTeamByIdentifier={'a': [free]})), Team('F', free=True))
        with self.assertRaisesRegex(Problem, 'lists no team'):
            signing.pick_team(XcodePreferences(DVTDeveloperAccountManagerAppleIDLists={'x': ['someone']}))
        with self.assertRaisesRegex(Problem, 'not signed in'):
            signing.pick_team({})

    def test_profile(self) -> None:
        known = {Path('soon'): profile(0.5), Path('distribution'): profile(300, develop=False), Path('other'): profile(9, 'T.x'),
                 Path('elsewhere'): profile(9, devices=('U2',)), Path('good'): profile(6), Path('older'): profile(3), Path('unread'): Profile()}
        self.assertEqual(signing.choose_profile(known, 'T.b', 'U1', NOW), Path('good'))
        self.assertRaises(signing.NoProfile, signing.choose_profile, {Path('soon'): profile(0.5)}, 'T.b', 'U1', NOW)
        self.assertIn('5 days', signing.check_profile(profile(5.1), 'U1', NOW))
        for refused in (profile(-1), profile(5, devices=('U2',)), Profile()):
            self.assertRaises(Problem, signing.check_profile, refused, 'U1', NOW)

    def test_identity(self) -> None:
        ours, other = (hashlib.sha1(name).hexdigest().upper() for name in (b'certificate', b'another'))
        listing = f'  1) {other} "Apple Development: A (X)"\n  2) {ours} "iPhone Distribution: B (Y)"\n'
        self.assertRaises(signing.NoProfile, signing.choose_identity, listing, profile(5))
        self.assertEqual(signing.choose_identity(f'{listing}  3) {ours} "Apple Development: C (Z)"\n', profile(5)), ours)

    def test_entitlements(self) -> None:
        own: signing.Rights = {MEMORY_LIMIT: True, 'com.apple.developer.icloud-services': ['CloudDocuments'], 'application-identifier': 'OLD'}
        merged = signing.merge_entitlements(own, profile(5), 'T.b', 'T')
        self.assertEqual(merged, {MEMORY_LIMIT: True, 'application-identifier': 'T.b', 'get-task-allow': True})

    def test_ad_hoc(self) -> None:
        app = self.folder / 'DmIOS.app'
        app.mkdir()
        shutil.copy('/usr/bin/true', app / 'DmIOS')
        information = {'CFBundleExecutable': 'DmIOS', 'CFBundleIdentifier': 'test.app', 'CFBundlePackageType': 'APPL'}
        (app / 'Info.plist').write_bytes(plistlib.dumps(information))
        signing.sign_ad_hoc(app)
        self.assertEqual(signing.entitlements_of(app), {MEMORY_LIMIT: True})


class Phone(Folder):
    def test_pick(self) -> None:
        near = [device('W'), device('N', 'localNetwork'), device('S', real=False)]
        self.assertEqual(phone.pick(near)['identifier'], 'W')
        self.assertEqual(phone.pick(near[1:])['identifier'], 'N')
        for devices, advice in (([], 'connect one'), ([device('A'), device('B')], '2 iPhones'), ([device('A', paired=False)], 'Trust'),
                                ([device('A', developer=False)], 'Developer Mode')):
            with self.assertRaisesRegex(Problem, advice):
                phone.pick(devices)

    def test_plan(self) -> None:
        for name, content in (('a', b'AAAA'), ('sub/b', b'BB'), ('c', b'CCC')):
            (self.folder / name).parent.mkdir(exist_ok=True)
            (self.folder / name).write_bytes(content)
        there = {'a': 4, 'sub/b': 2, 'c': 3}
        copied, pushed = phone.plan(self.folder, {'files': {}}, {})
        self.assertEqual(copied, ['a', 'c', 'sub/b'])
        self.assertEqual(phone.plan(self.folder, pushed, there)[0], [])
        self.assertEqual(phone.plan(self.folder, pushed, {'a': 4, 'c': 9})[0], ['c', 'sub/b'])
        (self.folder / 'a').write_bytes(b'ZZZZ')
        self.assertEqual(phone.plan(self.folder, pushed, there)[0], ['a'])


class Lifecycle(unittest.TestCase):
    GOOD = ('[red] texture 12 at 0x1', 'front: sceneDidEnterBackground (guest clock 40.1 s, audio callbacks 0)', 'audio paused (background)',
            '[nvn] graphics suspended: GPU work drained', 'front: sceneWillEnterForeground (guest clock 40.2 s, audio callbacks 0)',
            '[nvn] graphics resumed', 'audio resumed (foreground)', '[red] texture 99 at 0x2')

    def failed(self, *lines: str) -> list[str]:
        return [text for text, passed in lifecycle.judge('\n'.join(lines)) if not passed]

    def test_judge(self) -> None:
        self.assertEqual(self.failed(*self.GOOD), [])
        self.assertEqual(len(self.failed(*self.GOOD[:4])), 1)
        for i, text in ((2, 'audio paused'), (3, 'graphics suspended'), (5, 'graphics resumed'), (6, 'audio resumed')):
            self.assertIn(text, self.failed(*self.GOOD[:i], *self.GOOD[i + 1:])[0])
        self.assertIn('game time', self.failed(*[line.replace('40.2', '70.2') for line in self.GOOD])[0])
        self.assertIn('red line', self.failed(*self.GOOD, '[red] command buffer error 8')[0])


if __name__ == '__main__':
    unittest.main()
