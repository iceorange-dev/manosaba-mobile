"""Signing: the team Xcode knows, provisioning profiles, and a built app signed again instead of built again."""
import datetime
import hashlib
import plistlib
import re
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import TypedDict, cast

from problem import Problem

PROFILES = ('Library/MobileDevice/Provisioning Profiles', 'Library/Developer/Xcode/UserData/Provisioning Profiles')
MEMORY_LIMIT = 'com.apple.developer.kernel.increased-memory-limit'
Rights = dict[str, object]


class XcodeTeam(TypedDict):
    teamID: str
    isFreeProvisioningTeam: bool


class XcodePreferences(TypedDict, total=False):
    IDEProvisioningTeamByIdentifier: dict[str, list[XcodeTeam]]
    DVTDeveloperAccountManagerAppleIDLists: dict[str, list[object]]


class Profile(TypedDict, total=False):
    Entitlements: Rights
    ExpirationDate: datetime.datetime
    ProvisionedDevices: list[str]
    ProvisionsAllDevices: bool
    DeveloperCertificates: list[bytes]


@dataclass(frozen=True)
class Team:
    identifier: str
    free: bool


class NoProfile(Problem):
    """Xcode can make one"""


def now() -> datetime.datetime:
    return datetime.datetime.now(datetime.UTC)


def pick_team(preferences: XcodePreferences) -> Team:
    """The team Xcode is signed in with, a paid one first"""
    listed = [team for teams in preferences.get('IDEProvisioningTeamByIdentifier', {}).values() for team in teams]
    if listed:
        best = min(listed, key=lambda team: team['isFreeProvisioningTeam'])
        return Team(best['teamID'], best['isFreeProvisioningTeam'])
    if any(preferences.get('DVTDeveloperAccountManagerAppleIDLists', {}).values()):
        raise Problem('Xcode is signed in but lists no team yet: open Xcode → Settings → Accounts, wait for the team to show, then run again')
    raise Problem('Xcode is not signed in: Xcode → Settings → Accounts → + → Apple ID (a free account is enough), then run again')


def xcode_team() -> Team:
    done = subprocess.run(['defaults', 'export', 'com.apple.dt.Xcode', '-'], capture_output=True, check=False)
    return pick_team(cast(XcodePreferences, plistlib.loads(done.stdout)) if done.returncode == 0 else {})


def read_profile(path: Path) -> Profile:
    """Empty when the system cannot read it"""
    done = subprocess.run(['security', 'cms', '-D', '-i', str(path)], capture_output=True, check=False)
    return cast(Profile, plistlib.loads(done.stdout, aware_datetime=True)) if done.returncode == 0 else {}


def check_profile(profile: Profile, udid: str, at: datetime.datetime) -> str:
    """What is said about an app's own profile before it is installed; a Problem when the phone would refuse the app"""
    if 'ExpirationDate' not in profile:
        raise Problem('the app has no readable provisioning profile: build again')
    left = profile['ExpirationDate'] - at
    if left <= datetime.timedelta():
        raise Problem(f'the signature expired on {profile["ExpirationDate"]:%Y-%m-%d}: ios/run.sh resign')
    if not profile.get('ProvisionsAllDevices') and udid not in profile.get('ProvisionedDevices', []):
        raise Problem(f'the provisioning profile does not list this device ({udid}): register it in Xcode, then build again')
    return f'the signature is valid for {left.days} days and {left.seconds // 3600} hours'


def ends(profile: Profile) -> datetime.datetime:
    """Its last moment; one that does not say it has ended long ago"""
    return profile.get('ExpirationDate', datetime.datetime.min.replace(tzinfo=datetime.UTC))


def choose_profile(profiles: dict[Path, Profile], app_id: str, udid: str, at: datetime.datetime) -> Path:
    """The development profile for this app and phone that lasts longest, more than a day at least"""
    def fits(profile: Profile) -> bool:
        entitlements = profile.get('Entitlements', {})
        return (entitlements.get('application-identifier') == app_id and entitlements.get('get-task-allow') is True
                and udid in profile.get('ProvisionedDevices', []) and ends(profile) > at + datetime.timedelta(days=1))
    usable = [path for path, profile in profiles.items() if fits(profile)]
    if not usable:
        raise NoProfile('no development profile for this app and phone with more than a day left')
    return max(usable, key=lambda path: ends(profiles[path]))


def choose_identity(listing: str, profile: Profile) -> str:
    """The keychain's identity (its certificate's SHA-1) that the profile names; never a distribution one"""
    certificates = {hashlib.sha1(certificate).hexdigest().upper() for certificate in profile.get('DeveloperCertificates', [])}
    for digest, name in re.findall(r'\d+\) ([0-9A-F]{40}) "(.*)"', listing):
        if digest in certificates and 'Distribution' not in name:
            return digest
    raise NoProfile('the keychain holds no signing identity whose certificate the profile names')


def merge_entitlements(own: Rights, profile: Profile, app_id: str, team: str) -> Rights:
    """The app's own, as far as the profile allows them, with the team's identifiers"""
    wanted = own | {'application-identifier': app_id, 'com.apple.developer.team-identifier': team, 'get-task-allow': True}
    return {key: value for key, value in wanted.items() if key in profile.get('Entitlements', {})}


def entitlements_of(app: Path) -> Rights:
    done = subprocess.run(['codesign', '-d', '--entitlements', '-', '--xml', str(app)], capture_output=True, check=False)
    return cast(Rights, plistlib.loads(done.stdout)) if done.stdout else {}


def codesign(path: Path, identity: str, entitlements: Rights | None = None) -> None:
    with tempfile.NamedTemporaryFile(suffix='.plist') as file:
        plistlib.dump(entitlements or {}, file)
        file.flush()
        extra = ['--entitlements', file.name] if entitlements is not None else []
        command = ['codesign', '--force', '--sign', identity, '--timestamp=none', *extra, str(path)]
        done = subprocess.run(command, capture_output=True, text=True, check=False)
    if done.returncode:
        raise Problem(f'codesign {path.name}: {done.stderr.strip()}')


def sign_ad_hoc(app: Path) -> None:
    """A signer that sideloads the app takes from its signature which features to ask Apple for; unsigned it would get the default memory limit"""
    codesign(app, '-', {MEMORY_LIMIT: True})
    if entitlements_of(app) != {MEMORY_LIMIT: True}:
        raise Problem('the ad hoc signature does not carry the increased memory limit')


def resign(app: Path, bundle_id: str, team: str, udid: str) -> str:
    """Signs the built app again with the best profile on this Mac, its frameworks first"""
    app_id = f'{team}.{bundle_id}'
    profiles = {path: read_profile(path) for folder in PROFILES for path in (Path.home() / folder).glob('*.mobileprovision')}
    path = choose_profile(profiles, app_id, udid, now())
    listing = subprocess.run(['security', 'find-identity', '-v', '-p', 'codesigning'], capture_output=True, text=True, check=True).stdout
    identity = choose_identity(listing, profiles[path])
    entitlements = merge_entitlements(entitlements_of(app), profiles[path], app_id, team)
    (app / 'embedded.mobileprovision').write_bytes(path.read_bytes())
    for nested in sorted((app / 'Frameworks').glob('*')):
        codesign(nested, identity)
    codesign(app, identity, entitlements)
    if subprocess.run(['codesign', '-v', str(app)], check=False).returncode:
        raise Problem('the new signature does not verify')
    return f'signed again with {path.name}; the increased memory limit: {"yes" if MEMORY_LIMIT in entitlements else "no"}'
