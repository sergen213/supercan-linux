#!/usr/bin/env python3
"""Extract the supplied PhysX redistributable's DLL cabinets for private analysis only."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from source_inventory import inventory, pe_metadata, portable_path

SOURCE_SHA256 = '449ad1fd72e9ceb6738a921fd803d3da1671048e49b0f4248fa7bb9bde3a4732'
SOURCE_BYTES = 34013024
DLL_FILTER = '*.dll.*'
MEMBER = re.compile(r'[A-Za-z0-9_]+\.dll\.[0-9A-F]{8}(?:_[0-9A-F]{4}){3}_[0-9A-F]{12}')


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def selected_members(listing):
    members = {}
    for line in listing.splitlines():
        match = re.match(r'^\s*(\d+) \| [^|]+ \| (.*)$', line)
        if not match:
            continue
        size, name = match.groups()
        if '.dll.' not in name:
            continue
        portable_path(name)
        if not MEMBER.fullmatch(name):
            raise ValueError(f'unexpected filtered Cabinet name: {name!r}')
        if name.casefold() in {other.casefold() for other in members}:
            raise ValueError(f'duplicate filtered Cabinet member: {name}')
        members[name] = int(size)
    if not members or not any(name.startswith('PhysXCore.dll.') for name in members):
        raise ValueError('Cabinet listing contains no expected PhysXCore members')
    return members


def run(extractor, args):
    result = subprocess.run([str(extractor), *args], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, check=False)
    if result.returncode:
        raise ValueError(f'cabextract exited {result.returncode}: {result.stdout}')
    return result.stdout


def extract(source, destination, extractor):
    source = source.resolve(strict=True)
    destination = destination.absolute()
    if destination.exists() or destination.is_symlink():
        raise ValueError('destination must not exist')
    if source.stat().st_size != SOURCE_BYTES or digest(source) != SOURCE_SHA256:
        raise ValueError('not the supplied known-build PhysX redistributable')
    for parent in destination.parents:
        if parent.is_symlink():
            raise ValueError(f'symlink destination ancestor: {parent}')
    destination = destination.resolve()
    analysis_root = Path(__file__).resolve().parents[2] / 'analysis'
    if analysis_root not in destination.parents:
        raise ValueError('private reference output must be inside this repository analysis/ directory')
    if source.parent == destination or source.parent in destination.parents:
        raise ValueError('destination must not be inside the immutable source directory')
    listing = run(extractor, ['--list', str(source)])
    members = selected_members(listing)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.physx-stage-', dir=destination.parent) as temporary:
        stage = Path(temporary)
        payload = stage / 'payload'
        payload.mkdir()
        extraction_log = run(extractor, ['--no-overwrite', '--filter', DLL_FILTER,
                                         '--directory', str(payload), str(source)])
        rows = inventory(payload)
        if {row['path']: row['size'] for row in rows} != members:
            raise ValueError('extracted files do not match the validated Cabinet listing')
        libraries = {row['path']: pe_metadata(payload / row['path']) for row in rows}
        report = {'schema': 1, 'scope': 'private original-reference analysis only; not installed or executed',
                  'source': str(source), 'source_bytes': SOURCE_BYTES, 'source_sha256': SOURCE_SHA256,
                  'extractor': str(extractor), 'extractor_sha256': digest(extractor),
                  'format': 'embedded Microsoft Cabinet files read by cabextract; Wise script not executed',
                  'filter': DLL_FILTER, 'files': rows, 'pe_metadata': libraries}
        (stage / 'cabinet-list.log').write_text(listing, encoding='utf-8')
        (stage / 'extraction.log').write_text(extraction_log, encoding='utf-8')
        (stage / 'provenance.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
        (stage / 'payload.sha256').write_text(''.join(
            f"{row['sha256']}  {row['path']}\n" for row in rows), encoding='ascii')
        stage.rename(destination)
    print(json.dumps({'destination': str(destination), 'dll_files': len(rows),
                      'bytes': sum(row['size'] for row in rows)}, indent=2))


def self_check():
    valid = 'PhysXCore.dll.B475FE6B_CFD7_3DAD_AD27_058EDC10A03C'
    assert selected_members(f'   3032416 | 11.05.2010 13:47:44 | {valid}\n') == {valid: 3032416}
    for names in [[valid, valid.lower()], ['../PhysXCore.dll.' + 'A' * 36], ['PhysXCore.dll.bad']]:
        listing = ''.join(f' 1 | date | {name}\n' for name in names)
        try:
            selected_members(listing)
        except ValueError:
            pass
        else:
            raise AssertionError('accepted unsafe or colliding listing')
    print('PhysX extraction listing boundary checks passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', nargs='?', type=Path)
    parser.add_argument('destination', nargs='?', type=Path)
    parser.add_argument('--cabextract', type=Path)
    parser.add_argument('--self-check', action='store_true')
    args = parser.parse_args()
    if args.self_check:
        self_check()
        return
    if args.source is None or args.destination is None:
        parser.error('source and destination required')
    extractor = args.cabextract or shutil.which('cabextract')
    if not extractor:
        raise ValueError('native cabextract is required; do not execute the installer')
    extract(args.source, args.destination, Path(extractor).resolve(strict=True))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(f'extract_physx_reference: {error}')
