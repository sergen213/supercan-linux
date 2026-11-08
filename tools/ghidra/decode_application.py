#!/usr/bin/env python3
"""Read-only reference compiled-image extraction; preserves EXE/DLL author identity matching."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

from inspect_containers import inspect_pe
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'assets'))
from recover import lzss

SIGNATURE = b'\xaa\x55\x01JC\x02\0\x07'


def decode(game):
    exe_path, dll_path = game / 'supercan.exe', game / 'acknex.dll'
    if game.is_symlink() or exe_path.is_symlink() or dll_path.is_symlink():
        raise ValueError('symlink source')
    metadata = inspect_pe(exe_path)
    exe, dll = exe_path.read_bytes(), dll_path.read_bytes()
    offset = metadata['overlay_offset']
    header = exe[offset:offset + 0xa4]
    expected = dll.find(SIGNATURE)
    if len(header) != 0xa4 or header[:8] != SIGNATURE or expected < 0:
        raise ValueError('unrecognized compiled container')
    if header[0x8c:0x9f] != dll[expected + 0x8c:expected + 0x9f]:
        raise ValueError('EXE/DLL author identity mismatch; no relocking permitted')
    size = struct.unpack_from('<I', header, 0xa0)[0]
    if size != 10645504:
        raise ValueError('not the investigated reference compiled-image size')
    image = lzss(exe[offset + 0xa4:], size)
    return image, dict(source_sha256=metadata['sha256'], overlay_offset=offset,
                       unpacked_size=size, identity_match=True,
                       decoded_sha256=hashlib.sha256(image).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game_root', type=Path)
    parser.add_argument('output', type=Path, help='new private local analysis file')
    args = parser.parse_args()
    source, destination = args.game_root.resolve(), args.output.resolve()
    if source == destination or source in destination.parents or destination in source.parents:
        raise ValueError('source/destination overlap')
    if args.output.exists() or args.output.is_symlink():
        raise ValueError('output already exists')
    image, report = decode(args.game_root)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('xb') as stream:
        stream.write(image)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, struct.error) as error:
        raise SystemExit(str(error))
