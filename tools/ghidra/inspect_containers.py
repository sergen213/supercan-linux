#!/usr/bin/env python3
"""Read-only PE overlay/WDF reconnaissance. Does not decrypt or run game code."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def inspect_pe(path):
    data = path.read_bytes()
    if data[:2] != b'MZ' or len(data) < 64:
        raise ValueError('not a DOS/PE file')
    pe = struct.unpack_from('<I', data, 60)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise ValueError('not a PE file')
    machine, count = struct.unpack_from('<HH', data, pe + 4)
    optional_size = struct.unpack_from('<H', data, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from('<H', data, optional)[0]
    if magic != 0x10b:
        raise ValueError('only PE32 supported')
    entry, base = struct.unpack_from('<I', data, optional + 16)[0], struct.unpack_from('<I', data, optional + 28)[0]
    sections = []
    for index in range(count):
        offset = optional + optional_size + index * 40
        name = data[offset:offset + 8].rstrip(b'\0').decode('ascii')
        size, rva, raw_size, raw_offset = struct.unpack_from('<IIII', data, offset + 8)
        if raw_offset + raw_size > len(data):
            raise ValueError('section exceeds file')
        sections.append(dict(name=name, virtual_size=size, rva=rva, raw_size=raw_size, raw_offset=raw_offset))
    overlay_offset = max(s['raw_offset'] + s['raw_size'] for s in sections)
    # Security-directory data is file-addressed; disclose rather than mislabel it as game logic.
    cert_offset, cert_size = struct.unpack_from('<II', data, optional + 96 + 4 * 8)
    return dict(path=str(path), sha256=hashlib.sha256(data).hexdigest(), file_size=len(data), machine=hex(machine), image_base=hex(base), entry_rva=hex(entry), entry_address=hex(base + entry), sections=sections, certificate_offset=cert_offset, certificate_size=cert_size, overlay_offset=overlay_offset, overlay_size=len(data) - overlay_offset, overlay_prefix_hex=data[overlay_offset:overlay_offset + 32].hex())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game_root', type=Path)
    args = parser.parse_args()
    report = {'binaries': [inspect_pe(args.game_root / name) for name in ('supercan.exe', 'acknex.dll', 'ackphysX.dll')]}
    data = (args.game_root / 'acknex.wdf').read_bytes()
    report['wdf'] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'magic_hex': data[:4].hex(), 'prefix_u32_le': list(struct.unpack_from('<16I', data))}
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
