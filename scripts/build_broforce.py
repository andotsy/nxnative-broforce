#!/usr/bin/env python3
"""Build a local Broforce IPA from the complete v327680 ExeFS and RomFS."""
import argparse
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

import pack_dump

ROOT = Path(__file__).resolve().parents[1]
PROFILE = ROOT / 'dm/games/010060A00B53C000'
WORK = ROOT / 'build/broforce'
OUT = ROOT / 'build/Broforce.ipa'
VERSION = '1.1.3167'


def check_game(game):
    exe = game / 'exefs'
    if not (game / 'romfs/Data/StreamingAssets/sharedsounds.assetbundle').is_file():
        raise SystemExit('Expected the complete updated game under romfs/Data.')
    if pack_dump.program_id(exe / 'main.npdm') != int(PROFILE.name, 16):
        raise SystemExit('Expected Broforce, title ID ' + PROFILE.name)
    row = next(line for line in (PROFILE / 'game.tsv').read_text().splitlines()
               if line.startswith('build\tv327680\t'))
    for field in row.split('\t')[3:]:
        module, expected = field.split('=')
        with (exe / module).open('rb') as f:
            f.seek(0x40)
            if f.read(16).hex() != expected:
                raise SystemExit(f'{module} does not match Broforce {VERSION} (v327680).')


def package(stage):
    audit = json.loads((WORK / 'ipa/legacy-resource-audit.json').read_text())
    if (audit['target'] != 'a10x' or not audit['resource_checks_passed']
            or audit['issues'] or audit['shader_count'] != 764):
        raise SystemExit('Legacy renderer audit failed. Check build/broforce/ipa.')
    with zipfile.ZipFile(WORK / 'unsigned.ipa') as z:
        z.extractall(stage)
    app = stage / 'Payload/DmIOS.app'
    info = plistlib.loads((app / 'Info.plist').read_bytes())
    expected = {'CFBundleIdentifier': 'org.nxnative.broforce', 'MinimumOSVersion': '15.5',
                'CFBundleVersion': VERSION, 'CFBundleShortVersionString': VERSION,
                'DMChain': audit['chain'], 'DMLanguage': 'en-US'}
    for key, value in expected.items():
        if info.get(key) != value:
            raise SystemExit(f'Unexpected {key}, expected {value}, got {info.get(key)}')
    exe = app / info['CFBundleExecutable']
    for path in (stage / 'Payload').rglob('*'):
        path.chmod(0o755 if path.is_dir() or path == exe else 0o644)
    subprocess.run(['codesign', '--force', '--sign', '-', '--timestamp=none',
                    '--entitlements', PROFILE / 'ios.entitlements', app], check=True)
    subprocess.run(['codesign', '--verify', '--deep', '--strict', app], check=True)
    ent = subprocess.check_output(['codesign', '-d', '--entitlements', '-', '--xml', app])
    if plistlib.loads(ent) != plistlib.loads((PROFILE / 'ios.entitlements').read_bytes()):
        raise SystemExit('The signed app is missing its memory entitlements.')
    signed = stage / 'signed.ipa'
    with zipfile.ZipFile(signed, 'w', zipfile.ZIP_DEFLATED, compresslevel=3) as z:
        for path in sorted((stage / 'Payload').rglob('*')):
            store = path.is_dir() or path.suffix in ('.metallib', '.car', '.png')
            z.write(path, path.relative_to(stage), zipfile.ZIP_STORED if store else zipfile.ZIP_DEFLATED)
    signed.replace(OUT)
    print(f'Built {OUT}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path, help='directory containing exefs/ and romfs/')
    game = parser.parse_args().game.resolve()
    os.umask(0o077)
    try:
        check_game(game)
    except (OSError, pack_dump.Error) as error:
        parser.error(str(error))
    WORK.mkdir(parents=True, exist_ok=True)
    # A directory dump can optionally include the title's own icon and
    # language list. Remove stale metadata when rebuilding without them.
    cache = WORK / 'extract/v327680'
    cache.mkdir(parents=True, exist_ok=True)
    for name in ('control.nacp', 'icon.jpg'):
        (cache / name).unlink(missing_ok=True)
        if (game / name).is_file():
            shutil.copyfile(game / name, cache / name)
    env = dict(os.environ, DM_IOS_MIN='15.5', DM_IOS_DEPLOYMENT_TARGET='15.5',
               DM_LEGACY_TARGET='a10x', DM_IOS_RENDERER='legacy',
               DM_ENTITLEMENTS=str(PROFILE / 'ios.entitlements'),
               DM_APP_VERSION=VERSION,
               DM_GAMES_DIR=str(PROFILE.parent), DM_GAMES_FIRST='1')
    with tempfile.TemporaryDirectory(dir=WORK) as tmp:
        stage = Path(tmp)
        # pack_dump uses the base NPDM for identification. Only the complete
        # update supplies game contents. Expose just the two trees.
        dump = stage / 'input'
        update = dump / 'updates/327680'
        update.mkdir(parents=True)
        (dump / 'base').mkdir()
        (dump / 'base/exefs').symlink_to(game / 'exefs')
        for name in ('exefs', 'romfs'):
            (update / name).symlink_to(game / name)
        subprocess.run([sys.executable, 'scripts/build_ipa_from_nsp.py', dump,
                        '-p', 'v327680', '--work-dir', WORK, '--app-name', 'Broforce',
                        '--bundle-id', 'org.nxnative.broforce', '--language', 'en-US',
                        '--gpu', 'none', '--progress', 'lines', '--env-file', PROFILE / 'handheld.txt',
                        '--platform', 'ios', '--romfs', 'bundle', '--out', WORK / 'unsigned.ipa'],
                       cwd=ROOT, env=env, check=True)
        package(stage)


if __name__ == '__main__':
    main()
