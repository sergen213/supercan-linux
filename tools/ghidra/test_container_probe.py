#!/usr/bin/env python3
"""Small synthetic-input boundary check; never reads proprietary sources."""
import struct
import tempfile
from pathlib import Path
from inspect_containers import inspect_pe
from decode_application import decode, SIGNATURE


def main():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / 'synthetic.exe'
        image = bytearray(0x220)
        image[:2] = b'MZ'
        struct.pack_into('<I', image, 60, 0x80)
        image[0x80:0x84] = b'PE\0\0'
        struct.pack_into('<HH', image, 0x84, 0x14c, 1)
        struct.pack_into('<H', image, 0x94, 224)
        struct.pack_into('<H', image, 0x98, 0x10b)
        struct.pack_into('<I', image, 0xa8, 0x1000)
        struct.pack_into('<I', image, 0xb4, 0x400000)
        image[0x178:0x180] = b'.text\0\0\0'
        struct.pack_into('<IIII', image, 0x180, 16, 0x1000, 16, 0x200)
        path.write_bytes(image)
        report = inspect_pe(path)
        assert report['entry_address'] == '0x401000'
        assert report['overlay_offset'] == 0x210 and report['overlay_size'] == 16
        game = Path(directory) / 'game'
        game.mkdir()
        header = bytearray(0xa4)
        header[:8] = SIGNATURE
        struct.pack_into('<I', header, 0xa0, 10645504)
        (game / 'supercan.exe').write_bytes(image[:0x210] + header)
        header[0x8c] = 1
        (game / 'acknex.dll').write_bytes(header)
        try:
            decode(game)
        except ValueError as error:
            assert 'author identity mismatch' in str(error)
        else:
            raise AssertionError('mismatched EXE/DLL identity accepted')
        struct.pack_into('<I', image, 0x188, 0x10000)
        path.write_bytes(image)
        try:
            inspect_pe(path)
        except ValueError as error:
            assert str(error) == 'section exceeds file'
        else:
            raise AssertionError('out-of-bounds section accepted')
        path.write_bytes(b'not PE')
        try:
            inspect_pe(path)
        except ValueError:
            pass
        else:
            raise AssertionError('non-PE accepted')
    print('container probe synthetic boundaries passed')


if __name__ == '__main__':
    main()
