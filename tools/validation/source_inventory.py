#!/usr/bin/env python3
"""Read-only source inventories and exact comparisons; Python standard library only."""
import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import stat
import struct
import tempfile


def portable_path(name):
    parts = name.split('/')
    if (not name or any(p in ('', '.', '..') for p in parts)
            or any(ord(c) < 32 or ord(c) > 126 or c in '\\:*?"<>|' for c in name)
            or any(p.endswith((' ', '.')) for p in parts)
            or any(re.fullmatch(r'(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])', p.split('.')[0], re.I)
                   for p in parts)):
        raise ValueError(f'nonportable manifest path: {name!r}')
    return name


def inventory(root):
    root = Path(root).absolute()
    if root.is_symlink() or not root.is_dir():
        raise ValueError(f'root must be a real directory: {root}')
    records, seen = [], set()
    for directory, dirs, files in os.walk(root, followlinks=False):
        for name in sorted(dirs + files):
            path = Path(directory) / name
            relative = portable_path(path.relative_to(root).as_posix())
            key = relative.casefold()
            if key in seen:
                raise ValueError(f'case-insensitive path collision: {relative}')
            seen.add(key)
            info = path.lstat()
            if stat.S_ISLNK(info.st_mode):
                raise ValueError(f'symlink forbidden: {relative}')
            if stat.S_ISDIR(info.st_mode):
                continue
            if not stat.S_ISREG(info.st_mode):
                raise ValueError(f'not a regular file: {relative}')
            with path.open('rb') as stream:
                digest = hashlib.file_digest(stream, 'sha256').hexdigest()
                after = os.fstat(stream.fileno())
            if (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns) != (
                    after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns):
                raise ValueError(f'source changed during hashing: {relative}')
            records.append({'path': relative, 'size': info.st_size, 'sha256': digest})
    return sorted(records, key=lambda row: row['path'])


def comparison(left, right):
    left = {row['path']: row for row in left}
    right = {row['path']: row for row in right}
    common = sorted(left.keys() & right.keys())
    same = [name for name in common if left[name] == right[name]]
    changed = [{'path': name, 'preinstalled': left[name], 'setup': right[name]}
               for name in common if left[name] != right[name]]
    only_left = [left[name] for name in sorted(left.keys() - right.keys())]
    only_right = [right[name] for name in sorted(right.keys() - left.keys())]
    return {'counts': {'preinstalled': len(left), 'setup': len(right),
                       'identical': len(same), 'changed': len(changed),
                       'preinstalled_only': len(only_left), 'setup_only': len(only_right)},
            'identical': same, 'changed': changed,
            'preinstalled_only': only_left, 'setup_only': only_right}


def pe_metadata(path):
    """Read PE headers and RT_VERSION data, without executing the executable."""
    with Path(path).open('rb') as stream:
        if os.fstat(stream.fileno()).st_size == 0:
            return {'error': 'empty executable'}
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            return pe_resource_metadata(data)


def pe_resource_metadata(data):
    if data[:2] != b'MZ':
        return {'error': 'not MZ'}
    try:
        pe = struct.unpack_from('<I', data, 0x3c)[0]
        if data[pe:pe + 4] != b'PE\0\0':
            raise ValueError('not PE')
        machine, count, timestamp = struct.unpack_from('<HHI', data, pe + 4)
        optional_size = struct.unpack_from('<H', data, pe + 20)[0]
        optional = pe + 24
        magic = struct.unpack_from('<H', data, optional)[0]
        directory = optional + {0x10b: 96, 0x20b: 112}[magic]
        sections = []
        for index in range(count):
            entry = optional + optional_size + index * 40
            virtual_size, rva, raw_size, raw = struct.unpack_from('<IIII', data, entry + 8)
            sections.append((rva, raw_size, raw))

        def offset(rva, size):
            for base, length, raw in sections:
                if base <= rva and rva + size <= base + length:
                    result = raw + rva - base
                    if result + size <= len(data):
                        return result
            raise ValueError('unmapped resource RVA')

        resource_rva, resource_size = struct.unpack_from('<II', data, directory + 16)
        result = {'machine': f'0x{machine:04x}', 'coff_timestamp': timestamp,
                  'version_resources': []}
        if not resource_rva:
            return result
        resource = offset(resource_rva, resource_size)

        def entries(relative):
            if relative + 16 > resource_size:
                raise ValueError('resource directory out of bounds')
            named, ids = struct.unpack_from('<HH', data, resource + relative + 12)
            if relative + 16 + (named + ids) * 8 > resource_size:
                raise ValueError('resource entries out of bounds')
            return [struct.unpack_from('<II', data, resource + relative + 16 + i * 8)
                    for i in range(named + ids)]

        def leaves(relative, depth=0):
            if depth > 3:
                raise ValueError('resource tree too deep')
            for key, target in entries(relative):
                if target & 0x80000000:
                    yield from leaves(target & 0x7fffffff, depth + 1)
                else:
                    if target + 16 > resource_size:
                        raise ValueError('resource data entry out of bounds')
                    rva, size, codepage, reserved = struct.unpack_from('<IIII', data, resource + target)
                    start = offset(rva, size)
                    yield data[start:start + size]

        for key, target in entries(0):
            if key != 16 or not target & 0x80000000:
                continue
            for blob in leaves(target & 0x7fffffff):
                version = {}
                fixed = blob.find(b'\xbd\x04\xef\xfe')
                if fixed >= 0 and fixed + 52 <= len(blob):
                    words = struct.unpack_from('<13I', blob, fixed)
                    for label, high, low in [('file_version', words[2], words[3]),
                                             ('product_version', words[4], words[5])]:
                        version[label] = '.'.join(map(str, [high >> 16, high & 65535,
                                                          low >> 16, low & 65535]))
                for label in ['CompanyName', 'FileDescription', 'FileVersion',
                              'ProductName', 'ProductVersion', 'OriginalFilename']:
                    key_bytes = (label + '\0').encode('utf-16le')
                    position = blob.find(key_bytes)
                    if position >= 6:
                        length, value_length, value_type = struct.unpack_from('<HHH', blob, position - 6)
                        value_start = (position + len(key_bytes) + 3) & ~3
                        end = value_start + value_length * (2 if value_type == 1 else 1)
                        if end <= min(len(blob), position - 6 + length):
                            version[label] = blob[value_start:end].decode('utf-16le').split('\0', 1)[0]
                result['version_resources'].append(version)
        return result
    except (ValueError, KeyError, struct.error, UnicodeError) as error:
        return {'error': str(error)}


def emit_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, ensure_ascii=True) + '\n', encoding='utf-8')


def emit_manifest(path, rows):
    Path(path).write_text(''.join(f"{row['sha256']}  {row['path']}\n" for row in rows), encoding='ascii')


def forbid_source_output(output, roots):
    target = Path(output).resolve()
    for root in roots:
        source = Path(root).resolve()
        if target == source or source in target.parents:
            raise ValueError(f'output must not be inside source: {output}')


def sub_inventory(rows, prefix):
    return [dict(row, path=row['path'][len(prefix):]) for row in rows
            if row['path'].startswith(prefix)]


def self_check():
    """Small consumer-boundary check; no original sources required."""
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        (root / 'a').write_bytes(b'a')
        rows = inventory(root)
        assert rows == [{'path': 'a', 'size': 1,
                         'sha256': hashlib.sha256(b'a').hexdigest()}]
        assert comparison(rows, rows)['counts']['identical'] == 1
        assert comparison(rows, [])['counts']['preinstalled_only'] == 1
        (root / 'A').write_bytes(b'other')
        try:
            inventory(root)
        except ValueError:
            pass
        else:
            raise AssertionError('accepted case collision')
        (root / 'A').unlink()
        (root / 'link').symlink_to(root / 'a')
        try:
            inventory(root)
        except ValueError:
            pass
        else:
            raise AssertionError('accepted symlink')
    for name in ['../escape', 'a\\b', 'a\nb', '/absolute', 'a/../b', 'a\tb', 'CON.txt']:
        try:
            portable_path(name)
        except ValueError:
            pass
        else:
            raise AssertionError(f'accepted unsafe path {name!r}')
    print('source inventory boundary checks passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    inv = commands.add_parser('inventory')
    inv.add_argument('root', type=Path)
    inv.add_argument('output', type=Path, help='JSON inventory with relative paths, sizes and hashes')
    inv.add_argument('--manifest', type=Path)
    compare = commands.add_parser('compare')
    compare.add_argument('preinstalled', type=Path, help='original distribution directory')
    compare.add_argument('setup', type=Path, help='original setup distribution directory')
    compare.add_argument('app', type=Path, help='extracted installer app root')
    compare.add_argument('--output', type=Path, default=Path('analysis/source-comparison.json'))
    compare.add_argument('--manifest-dir', type=Path, default=Path('docs/manifests'))
    commands.add_parser('self-check')
    args = parser.parse_args()
    if args.command == 'self-check':
        self_check()
    elif args.command == 'inventory':
        for output in [args.output, args.manifest]:
            if output:
                forbid_source_output(output, [args.root])
        rows = inventory(args.root)
        emit_json(args.output, rows)
        if args.manifest:
            args.manifest.parent.mkdir(parents=True, exist_ok=True)
            emit_manifest(args.manifest, rows)
        print(f'{len(rows)} files, {sum(row["size"] for row in rows)} bytes')
    else:
        roots = [args.preinstalled, args.setup, args.app]
        for output in [args.output, args.manifest_dir]:
            forbid_source_output(output, roots)
        pre, setup, app = map(inventory, roots)
        pre_app = sub_inventory(pre, 'SuperCan/')
        if not pre_app or not (args.app / 'Game/supercan.exe').is_file():
            raise ValueError('expected preinstalled SuperCan/ and extracted app/Game/supercan.exe')
        pre_game, app_game = sub_inventory(pre_app, 'Game/'), sub_inventory(app, 'Game/')
        report = {'schema': 1, 'sources': dict(zip(['preinstalled', 'setup', 'app'], map(str, roots))),
                  'application': comparison(pre_app, app), 'game': comparison(pre_game, app_game),
                  'totals': {name: {'files': len(rows), 'bytes': sum(row['size'] for row in rows)}
                             for name, rows in [('preinstalled', pre), ('setup', setup), ('app', app)]},
                  'pe_metadata': {name: {row['path']: pe_metadata(root / row['path']) for row in rows
                                         if re.search(r'\.(exe|dll)(?:\$\d+)?$', row['path'], re.I)}
                                  for name, root, rows in [('preinstalled', args.preinstalled / 'SuperCan', pre_app),
                                                           ('setup', args.app, app),
                                                           ('setup_distribution', args.setup, setup)]}}
        args.manifest_dir.mkdir(parents=True, exist_ok=True)
        for name, rows in [('preinstalled', pre), ('setup', setup), ('setup-payload', app),
                           ('game-preinstalled', pre_game), ('game-setup', app_game)]:
            emit_manifest(args.manifest_dir / f'{name}.sha256', rows)
            emit_json(args.manifest_dir / f'{name}.json', rows)
        emit_json(args.output, report)
        print(json.dumps({'application': report['application']['counts'],
                          'game': report['game']['counts'], 'totals': report['totals']}, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(f'source_inventory: {error}')
