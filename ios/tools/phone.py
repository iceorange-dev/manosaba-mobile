"""The iPhone over devicectl: which one, its app's files, and game data copied by content."""
import datetime
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path
from typing import TypedDict, cast

from problem import Problem


class Hardware(TypedDict):
    udid: str
    reality: str
    platform: str


class Connection(TypedDict, total=False):
    transportType: str
    tunnelState: str
    pairingState: str


class DeviceState(TypedDict, total=False):
    developerModeStatus: str


class Device(TypedDict):
    identifier: str
    hardwareProperties: Hardware
    connectionProperties: Connection
    deviceProperties: DeviceState


class Metadata(TypedDict):
    size: int


class Resources(TypedDict, total=False):
    isDirectory: bool


class RemoteFile(TypedDict):
    relativePath: str
    metadata: Metadata
    resources: Resources


class App(TypedDict):
    bundleIdentifier: str


class Answer(TypedDict, total=False):
    """What devicectl's --json-output holds under "result", by question"""
    devices: list[Device]
    apps: list[App]
    files: list[RemoteFile]


class Pushed(TypedDict):
    """The files of the last push: size, time, SHA-256"""
    files: dict[str, tuple[int, int, str]]


def devicectl(*arguments: str, environment: dict[str, str] | None = None) -> str | None:
    """Its output, or None when it failed"""
    done = subprocess.run(['xcrun', 'devicectl', *arguments], capture_output=True, text=True, check=False, env=os.environ | (environment or {}))
    return done.stdout if done.returncode == 0 else None


def ask(*arguments: str) -> Answer:
    with tempfile.TemporaryDirectory() as folder:
        answer = Path(folder) / 'answer.json'
        if devicectl(*arguments, '--json-output', str(answer)) is None:
            return {}
        return cast(dict[str, Answer], json.loads(answer.read_text())).get('result', {})


def pick(devices: list[Device]) -> Device:
    """The one iPhone or iPad at hand: a wired one before one reached over the network"""
    phones = [device for device in devices if (hardware := device['hardwareProperties'])['reality'] == 'physical'
              and hardware['platform'] in ('iOS', 'iPadOS')]
    wired = [device for device in phones if device['connectionProperties'].get('transportType') == 'wired']
    near = wired or [device for device in phones if device['connectionProperties'].get('tunnelState') == 'connected']
    if len(near) != 1:
        raise Problem(f'{len(near)} iPhones connected: connect one with a cable and unlock it, or name one with DM_DEVICE')
    if near[0]['connectionProperties'].get('pairingState') != 'paired':
        raise Problem('the iPhone does not trust this Mac yet: tap Trust on the phone and enter its passcode')
    if near[0]['deviceProperties'].get('developerModeStatus') != 'enabled':
        raise Problem('developer mode is off on the iPhone: Settings → Privacy & Security → Developer Mode, restart, unlock')
    return near[0]


def sha256(path: Path) -> str:
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def files_below(folder: Path) -> Iterator[tuple[str, Path]]:
    for path in sorted(folder.rglob('*')):
        if path.is_file() and path.name != '.DS_Store':
            yield str(path.relative_to(folder)), path


def plan(source: Path, last: Pushed, there: dict[str, int]) -> tuple[list[str], Pushed]:
    """What to copy, as the phone lacks it, holds it at another size, or it changed since the last push; and what the phone then has"""
    copied, after = list[str](), Pushed(files={})
    for name, path in files_below(source):
        size, time = path.stat().st_size, path.stat().st_mtime_ns
        old = last['files'].get(name)
        digest = old[2] if old and (old[0], old[1]) == (size, time) else sha256(path)
        after['files'][name] = (size, time, digest)
        if there.get(name) != size or old is None or old[2] != digest:
            copied.append(name)
    return copied, after


@dataclass(frozen=True)
class Phone:
    """An app on a phone; notes: where the pushes, backups and logs are kept on this Mac"""
    device: str
    udid: str
    bundle_id: str
    notes: Path

    def _container(self) -> tuple[str, ...]:
        return '--device', self.device, '--domain-type', 'appDataContainer', '--domain-identifier', self.bundle_id

    def fetch(self, source: str, destination: Path) -> bool:
        return devicectl('device', 'copy', 'from', *self._container(), '--source', source, '--destination', str(destination)) is not None

    def back_up(self, name: str) -> Path | None:
        """The app's Documents (the saves) with the SHA-256 of each file, before an install; None when the app is not there yet"""
        apps = ask('device', 'info', 'apps', '--device', self.device).get('apps', [])
        if not any(app['bundleIdentifier'] == self.bundle_id for app in apps):
            return None
        folder = self.notes / 'backup' / f'{name}-{datetime.datetime.now().astimezone():%Y%m%d-%H%M%S}'
        folder.mkdir(parents=True, exist_ok=True)
        if not self.fetch('Documents', folder):
            raise Problem("backing up the app's Documents failed: not installed")
        (folder / 'manifest.json').write_text(json.dumps({file: sha256(path) for file, path in files_below(folder)}, indent=1))
        return folder

    def install(self, app: Path) -> None:
        if devicectl('device', 'install', 'app', '--device', self.device, str(app)) is None:
            raise Problem('the install failed: is the phone unlocked?')

    def launch(self, environment: dict[str, str]) -> None:
        """Starts the app, ending a running one"""
        child = {f'DEVICECTL_CHILD_{name}': value for name, value in environment.items()}
        if devicectl('device', 'process', 'launch', '--device', self.device, '--terminate-existing', self.bundle_id, environment=child) is None:
            raise Problem('the launch failed: is the phone unlocked, and the developer trusted (Settings → General → VPN & Device Management)?')

    def push(self, source: Path, destination: str) -> str:
        """Copies a folder of game data by content (devicectl merges a folder into the one there); what it did"""
        source = source.resolve()   # (devicectl does not follow a link to a folder)
        record = self.notes / 'pushed' / f'{self.device}_{self.bundle_id}_{Path(destination).name}.json'
        last = cast(Pushed, json.loads(record.read_text())) if record.exists() else Pushed(files={})
        listed = ask('device', 'info', 'files', *self._container(), '--subdirectory', destination).get('files', [])
        there = {file['relativePath']: file['metadata']['size'] for file in listed if not file['resources'].get('isDirectory')}
        copied, after = plan(source, last, there)
        with tempfile.TemporaryDirectory(dir=self.notes) as stage:
            for name in copied if len(copied) < len(after['files']) else []:
                (Path(stage) / name).parent.mkdir(parents=True, exist_ok=True)
                try:
                    (Path(stage) / name).hardlink_to(source / name)
                except OSError:   # another volume
                    shutil.copyfile(source / name, Path(stage) / name)
            origin = source if len(copied) == len(after['files']) else Path(stage)
            if copied and devicectl('device', 'copy', 'to', *self._container(), '--source', str(origin), '--destination', destination) is None:
                raise Problem('the copy failed; run push-data again to go on')
        record.parent.mkdir(parents=True, exist_ok=True)
        record.write_text(json.dumps(after))
        size = sum(after['files'][name][0] for name in copied) / 1e6
        return f'{len(copied)} of {len(after["files"])} files copied, {size:.1f} MB'
