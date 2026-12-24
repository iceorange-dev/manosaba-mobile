#!/usr/bin/env python3
"""ios/run.sh <command>: builds, installs and runs the iOS app of a game (DM_GAME, games/<id>/game.json; workspace paths are relative to DM_ROOT)

  build              generate Gen/ and the Xcode project, build the app (log: $DM_ROOT/run/ios/build.log)
  ipa                the same build without your signature, to sign yourself: $DM_ROOT/run/ios/<game>.ipa; DM_IPA_DATA=1: with the game's RomFS and
                     fonts inside (<game>-data.ipa)
  install            install the built app; the signature is checked and the app's Documents are backed up first
  resign             sign the built app again with a fresh profile and install it (a free account's lasts 7 days); Xcode is asked for a profile when
                     there is none, or at once with DM_RESIGN_RENEW=1
  push-data [what]   copy the game's RomFS and fonts into the app, only what changed; what: romfs, sysfont (default both)
  launch [seconds]   start the app, wait (30 s), fetch its log
  log                fetch the log now
  lifecycle [at] [length]   a simulated trip to the background at 40 s for 20 s, judged from the log: LIFECYCLE OK | RED
  sim-build          the build for the iOS Simulator, with its shaders
  sim-run [seconds]  run it on a Simulator (DM_SIM_DEVICE, default iPhone 17 Pro), wait (60 s), fetch a screenshot and the log. The game data is
                     cloned in once (DM_SIM_DATA=fresh: again); DM_SIM_ENV="A=1 B=2": switches; DM_SIM_BG=<at>,<length>: a real trip to the
                     background, judged
  sim-stop           shut the Simulators down

Builds: DM_DEVICE_FAMILY=1 iPhone only, DM_FREE_ACCOUNT=1 a free team (asked of Xcode when no team is set), DM_ENV_FILE=<file> switches read at
launch, as Documents/env.txt is, DM_PRODUCT=<folder> another product than the profile's."""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable
from dataclasses import dataclass
from functools import cached_property
from pathlib import Path
from typing import TypedDict, cast

sys.path.extend(str(Path(__file__).resolve().parent.parent.parent / folder) for folder in ('ios/tools', 'tools'))

import bundle
import gen_game
import lifecycle
import phone
import shaders
import signing
from bundle import REPO
from phone import Phone
from problem import Problem
from signing import NoProfile, Team

IOS = REPO / 'ios'
DATA = {'romfs': 'RomFS', 'sysfont': 'sysfont'}   # the profile's name: the folder's name inside an app
COMPRESSED = '.zs:.webm:.mp4:.png:.jpg:.ogg:.opus'   # stored in an IPA as they are
XCODE_STOPS = {   # what xcodebuild's log says: what to do
    'BUILD INTERRUPTED': 'the keychain asked to let Xcode use your signing key: click Always Allow in its dialog on this screen, then run again',
    'Please download and install the platform': 'this Xcode has no iOS platform: xcodebuild -downloadPlatform iOS, then run again',
    'The device needs to be unlocked': 'unlock the phone and run again'}


class Simulator(TypedDict):
    name: str
    udid: str


class Simulators(TypedDict):
    devices: dict[str, list[Simulator]]


def say(text: str) -> None:
    print(f'[{time.strftime("%H:%M:%S")}] {text}', flush=True)


def switch(name: str) -> bool:
    return os.environ.get(name) == '1'


def xcodebuild(log: Path, folder: Path, project: str, *arguments: str) -> None:
    with log.open('w') as output:
        done = subprocess.run(['xcodebuild', '-project', f'{project}.xcodeproj', '-scheme', project, *arguments, 'build'], cwd=folder, stdout=output,
                              stderr=subprocess.STDOUT, check=False)
    if done.returncode:
        text = log.read_text(errors='replace')
        errors = [line for line in text.splitlines() if 'error:' in line][:20]
        advice = [help_text for sign, help_text in XCODE_STOPS.items() if sign in text]
        raise Problem('\n'.join([f'the build failed (see {log})', *errors, *advice]))


@dataclass(frozen=True)
class Workspace:
    root: Path
    game: gen_game.Game

    @cached_property
    def run(self) -> Path:
        folder = self.root / 'run/ios'
        folder.mkdir(parents=True, exist_ok=True)
        return folder

    def path(self, name: str) -> Path:
        return self.root / self.game['workspace'][name]

    @cached_property
    def product(self) -> Path:
        return self.root / os.environ.get('DM_PRODUCT', self.game['workspace']['product'])

    @cached_property
    def team(self) -> Team:
        if identifier := os.environ.get('DM_TEAM_ID'):
            return Team(identifier, switch('DM_FREE_ACCOUNT'))
        team = signing.xcode_team()
        say(f'the team Xcode is signed in with ({"free" if team.free else "paid"}); DM_TEAM_ID in ios/local.env chooses another')
        return team

    @cached_property
    def bundle_id(self) -> str:
        return os.environ.get('DM_BUNDLE_ID') or f'dm.{self.game["id"]}.{self.team.identifier.lower()}'

    @cached_property
    def phone(self) -> Phone:
        device, udid = os.environ.get('DM_DEVICE'), os.environ.get('DM_IOS_UDID')
        if not device or not udid:
            devices = phone.ask('list', 'devices').get('devices', [])
            found = next((one for one in devices if device in (one['identifier'], one['hardwareProperties']['udid'])), None) or phone.pick(devices)
            device, udid = found['identifier'], found['hardwareProperties']['udid']
        return Phone(device, udid, self.bundle_id, self.run)

    def app(self, kind: str = 'dd', platform: str = 'iphoneos') -> Path:
        """The built app: the signed one (dd), the unsigned one (dd-ipa) or the Simulator's (dd-sim)"""
        return self.run / kind / f'Build/Products/Release-{platform}/DmIOS.app'


def generate(space: Workspace, *, simulator: bool, free_team: bool) -> None:
    """Gen/ and the Xcode project"""
    gen, game = IOS / 'Gen', space.game
    shutil.rmtree(gen, ignore_errors=True)
    (gen / 'dm').mkdir(parents=True)
    if not (space.product / 'main.patched.bin').exists():
        raise Problem(f'no product at {space.product}: tools/build_product.sh')
    settings = bundle.host_settings(gen, game['id'])
    writable = ' '.join(f'-Wl,-segprot,__DM{name}W,rw,rw' for name in game['modules'])
    settings += [f'OTHER_LDFLAGS = $(inherited) $(DM_FRAMEWORKS) {writable}', f'DM_GAME_NAME = {game["id"]}']
    (gen / 'dm.xcconfig').write_text('\n'.join(settings) + '\n')
    (gen / 'embed.S').write_text('\n'.join(line for name in game['modules'] for line in bundle.embedded(name, space.product)) + '\n')
    for table in [f'{name}.{kind}.tsv' for name in game['modules'] for kind in ('fixups', 'gates')]:
        shutil.copyfile(space.product / table, gen / 'dm' / table)
    if switches := os.environ.get('DM_ENV_FILE'):
        shutil.copyfile(switches, gen / 'dm/env.txt')
    chain = f'b-{chain_version()}'
    keys = shaders.keys_of(space.path('shader_capture'))
    libraries = space.path('msl_ios') / chain
    if simulator:
        libraries = space.root / 'build/ios/sim' / game['id'] / chain
        shaders.compile_for_simulator(keys, space.path('msl_mac') / chain, libraries)
    say(shaders.pack(keys, libraries, gen / 'msl' / chain))
    bundle.write_names(gen / 'Names', game['title'], game['languages'])
    bundle.write_icon(gen / 'AppAssets.xcassets', space.path('icon'))
    spec = bundle.variant((IOS / 'project.yml').read_text(), game['languages'], free_team=free_team)
    os.environ |= {'DM_BUNDLE_ID': space.bundle_id}   # (project.yml takes both from the environment)
    bundle.generate_project(IOS, spec)


def chain_version() -> str:
    found = re.search(r'DMSH_CHAIN "(\w+)"', (REPO / 'gfx/nvn/dmsh_chain.h').read_text())
    if not found:
        raise Problem('gfx/nvn/dmsh_chain.h names no shader chain')
    return found[1]


def build_settings() -> list[str]:
    """The build number is the commit's time, 1 for a tree with changes"""
    changed = subprocess.run(['git', 'status', '--porcelain', '--untracked-files=no'], cwd=REPO, capture_output=True, text=True, check=False)
    commit = subprocess.run(['git', 'log', '-1', '--format=%ct'], cwd=REPO, capture_output=True, text=True, check=False)
    number = commit.stdout.strip() if commit.returncode == 0 and not changed.stdout else '1'
    family = os.environ.get('DM_DEVICE_FAMILY')
    return [f'DM_BUILD_NUMBER={number}', *([f'DM_DEVICE_FAMILY={family}'] if family else [])]


def build(space: Workspace) -> None:
    team = space.team
    os.environ['DM_TEAM_ID'] = team.identifier
    generate(space, simulator=False, free_team=team.free)
    destination = ['-destination', 'generic/platform=iOS']
    if team.free:   # Apple makes a free team's profile for a phone it is shown; a locked one has two minutes to be unlocked
        destination = ['-destination', f'id={space.phone.udid}', '-allowProvisioningDeviceRegistration', '-destination-timeout', '120']
    say(f'building {space.game["title"]}')
    xcodebuild(space.run / 'build.log', IOS, 'DmIOS', '-configuration', 'Release', *destination, '-derivedDataPath', str(space.run / 'dd'),
               '-allowProvisioningUpdates', *build_settings())
    say(f'built {space.app()}')


def ipa(space: Workspace) -> None:
    generate(space, simulator=False, free_team=switch('DM_FREE_ACCOUNT'))
    say(f'building {space.game["title"]} unsigned')
    xcodebuild(space.run / 'build.log', IOS, 'DmIOS', '-configuration', 'Release', '-destination', 'generic/platform=iOS', '-derivedDataPath',
               str(space.run / 'dd-ipa'), 'CODE_SIGNING_ALLOWED=NO', *build_settings())
    with_data = switch('DM_IPA_DATA')
    made = space.run / f'{space.game["id"]}{"-data" if with_data else ""}.ipa'
    made.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(dir=space.run) as folder:
        app = Path(folder) / 'Payload/DmIOS.app'
        subprocess.run(['ditto', str(space.app('dd-ipa')), str(app)], check=True)
        for name, inside in DATA.items() if with_data else ():
            subprocess.run(['ditto', str(space.path(name).resolve(strict=True)), str(app / inside)], check=True)
        subprocess.run(['xattr', '-cr', str(app)], check=True)
        signing.sign_ad_hoc(app)
        subprocess.run(['zip', '-qryX', '-n', COMPRESSED, str(made), 'Payload', '-x', '*/.DS_Store'], cwd=folder, check=True)
    size = made.stat().st_size
    say(f'packaged {made} ({size / 1e9:.2f} GB)')
    if size > 4 << 30:
        say('above 4 GB: iOS has refused such an IPA (PackageExtractionFailed). If it does, build without DM_IPA_DATA and use push-data')


def install(space: Workspace) -> None:
    app = space.app()
    if not app.is_dir():
        raise Problem(f'no built app at {app}: ios/run.sh build')
    say(signing.check_profile(signing.read_profile(app / 'embedded.mobileprovision'), space.phone.udid, signing.now()))
    if backup := space.phone.back_up(space.game['id']):
        say(f"the app's Documents backed up to {backup}")
    space.phone.install(app)
    say('installed')


def ask_xcode_for_profile(space: Workspace) -> None:
    """Builds a minimal app with this app's bundle ID and entitlements (tools/prov): Xcode makes the profile to sign it"""
    say('asking Xcode for a development profile')
    with tempfile.TemporaryDirectory(dir=space.run) as name:
        folder = Path(name)
        shutil.copyfile(IOS / 'tools/prov/main.m', folder / 'main.m')
        spec = (IOS / 'tools/prov/project.yml').read_text()
        (folder / 'project.yml').write_text(spec.replace('DMBID', space.bundle_id).replace('DMTEAM', space.team.identifier))
        shutil.copyfile(IOS / 'Sources/DmIOS.entitlements', folder / 'Prov.entitlements')   # (as the last build left them)
        subprocess.run(['xcodegen', 'generate', '-q'], cwd=folder, check=True)
        xcodebuild(space.run / 'prov.log', folder, 'Prov', '-configuration', 'Debug', '-destination', f'id={space.phone.udid}', '-derivedDataPath',
                   'dd', '-allowProvisioningUpdates', '-allowProvisioningDeviceRegistration', '-destination-timeout', '120')


def resign(space: Workspace) -> None:
    def sign() -> str:
        return signing.resign(space.app(), space.bundle_id, space.team.identifier, space.phone.udid)

    if not space.app().is_dir():
        raise Problem(f'no built app at {space.app()}: ios/run.sh build')
    if switch('DM_RESIGN_RENEW'):
        ask_xcode_for_profile(space)
    try:
        said = sign()
    except NoProfile:
        ask_xcode_for_profile(space)
        said = sign()
    say(said)
    install(space)


def fetch_log(space: Workspace, name: str = 'boot.txt') -> str:
    log = space.run / name
    if not any(space.phone.fetch(f'Documents/{source}', log) for source in ('boot.txt', 'boot.launch.txt')):
        raise Problem('no log on the phone')
    return show_log(log)


def show_log(log: Path) -> str:
    text = log.read_text(errors='replace')
    print('\n'.join(text.splitlines()[-40:]))
    say(f'log: {log}')
    return text


def launch(space: Workspace, seconds: str = '30') -> None:
    space.phone.launch({})
    say(f'launched, waiting {seconds} s')
    time.sleep(int(seconds))
    fetch_log(space)


def report(log: str) -> None:
    results = lifecycle.judge(log)
    for text, passed in results:
        print('✓' if passed else '✗', text)
    if not all(passed for _, passed in results):
        raise Problem('LIFECYCLE RED')
    print('LIFECYCLE OK')


def run_lifecycle(space: Workspace, at: str = '40', length: str = '20') -> None:
    space.phone.launch({'DM_TEST_BG': f'{at},{length}'})
    seconds = int(at) + int(length) + 40
    say(f'launched, waiting {seconds} s')
    time.sleep(seconds)
    report(fetch_log(space, 'lifecycle_boot.txt'))


def push_data(space: Workspace, *names: str) -> None:
    for name in names or DATA:
        say(f'{name}: {space.phone.push(space.path(name), f"Library/Application Support/{name}")}')


def sim_build(space: Workspace) -> None:
    os.environ['DM_TEAM_ID'] = ''
    generate(space, simulator=True, free_team=False)
    say(f'building {space.game["title"]} for the Simulator')
    xcodebuild(space.run / 'build-sim.log', IOS, 'DmIOS', '-configuration', 'Release', '-sdk', 'iphonesimulator', '-destination',
               'generic/platform=iOS Simulator', '-derivedDataPath', str(space.run / 'dd-sim'), 'ARCHS=arm64', 'ONLY_ACTIVE_ARCH=NO',
               'CODE_SIGNING_ALLOWED=NO', *build_settings())
    say(f'built {space.app("dd-sim", "iphonesimulator")}')


def simctl(*arguments: str) -> str:
    return subprocess.run(['xcrun', 'simctl', *arguments], capture_output=True, text=True, check=True).stdout


def clone_data(space: Workspace, support: Path) -> None:
    """The game data in the app's container, sharing its blocks with the workspace's (a link would make iOS ask for the folder it leads to)"""
    support.mkdir(parents=True, exist_ok=True)
    for name in DATA:
        if os.environ.get('DM_SIM_DATA') == 'fresh':
            shutil.rmtree(support / name, ignore_errors=True)
        if not (support / name).is_dir():
            part = support / f'{name}.part'
            shutil.rmtree(part, ignore_errors=True)
            subprocess.run(['cp', '-cR', str(space.path(name).resolve(strict=True)), str(part)], check=True)
            part.rename(support / name)


def sim_run(space: Workspace, seconds: str = '60') -> None:
    wanted = os.environ.get('DM_SIM_DEVICE', 'iPhone 17 Pro')
    listed = cast(Simulators, json.loads(simctl('list', 'devices', 'available', '-j')))
    device = next((one['udid'] for some in listed['devices'].values() for one in some if wanted in (one['name'], one['udid'])), None)
    if device is None:
        raise Problem(f'no Simulator "{wanted}" (xcrun simctl list devices available)')
    subprocess.run(['xcrun', 'simctl', 'boot', device], capture_output=True, check=False)   # (it may run already)
    simctl('bootstatus', device, '-b')
    simctl('install', device, str(space.app('dd-sim', 'iphonesimulator')))
    container = Path(simctl('get_app_container', device, space.bundle_id, 'data').strip())
    clone_data(space, container / 'Library/Application Support')
    log = container / 'Documents/boot.txt'
    log.unlink(missing_ok=True)
    os.environ |= {f'SIMCTL_CHILD_{name}': value for name, _, value in (pair.partition('=') for pair in os.environ.get('DM_SIM_ENV', '').split())}
    simctl('launch', '--terminate-running-process', device, space.bundle_id)
    say(f'launched on {wanted}')
    trip = os.environ.get('DM_SIM_BG')
    if trip:
        at, length = trip.split(',')
        time.sleep(int(at))
        simctl('launch', device, 'com.apple.Preferences')   # the Settings app comes to the front
        time.sleep(int(length))
        simctl('launch', device, space.bundle_id)
    time.sleep(int(seconds))
    simctl('io', device, 'screenshot', str(space.run / 'sim.png'))
    shutil.copyfile(log, space.run / 'sim_boot.txt')
    text = show_log(space.run / 'sim_boot.txt')
    if trip:
        report(text)


def sim_stop(_space: Workspace) -> None:
    simctl('shutdown', 'all')
    say('Simulators shut down')


def log(space: Workspace) -> None:
    fetch_log(space)


COMMANDS: dict[str, Callable[..., None]] = {
    'build': build, 'ipa': ipa, 'install': install, 'resign': resign, 'push-data': push_data, 'launch': launch, 'log': log,
    'lifecycle': run_lifecycle, 'sim-build': sim_build, 'sim-run': sim_run, 'sim-stop': sim_stop}


def main() -> int:
    command = COMMANDS.get(sys.argv[1]) if len(sys.argv) > 1 else None
    if command is None:
        print(__doc__)
        return 2
    root = Path(os.environ.get('DM_ROOT') or Path.home() / 'dm-work')
    try:
        command(Workspace(root, gen_game.load(REPO / 'games' / os.environ.get('DM_GAME', 'manosaba') / 'game.json')), *sys.argv[2:])
    except Problem as problem:
        say(f'[red] {problem}')
        return 1
    except subprocess.CalledProcessError as failed:
        say(f'[red] {" ".join(failed.cmd[:3])} failed: {(failed.stderr or "")[-500:]}')
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
