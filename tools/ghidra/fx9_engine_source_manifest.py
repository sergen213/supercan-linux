#!/usr/bin/env python3
"""Parent-only static PE source evidence; never executes or claims runtime parity.

The CLI writes a new private manifest, refusing to overwrite existing evidence.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

from compiled_bindings import ENGINE_SHA256, bounds, u32

IMAGE_BASE = 0x10000000
TARGETS = (0x1001e5d0, 0x10054f00, 0x10057590)
NUMERIC_TARGETS = (0x10004bb0, 0x10004bf0)
PRIVATE_ROOT = Path(__file__).resolve().parents[2] / 'analysis/ghidra/private-fx-evidence'
MAX_DLL = 128 * 1024 * 1024
MAX_MACHINE = 8 * 1024 * 1024
MAX_C = 2 * 1024 * 1024
MAX_RECORD = 64 * 1024
MAX_RECORDS = 16384
MAX_BODY = 1024 * 1024
MAX_OUTPUT = 16 * 1024 * 1024
DATA_WINDOWS = (
    ('switch_table', 0x10057db8, 16),
    ('matrix_multiply_thunk', 0x10093316, 6),
    ('name_literal_window', 0x1018dde0, 16),
    ('name_literal_window', 0x1018f4d4, 20),
    ('name_literal_window', 0x1018f3cc, 16),
    ('name_literal_window', 0x1018f28c, 16),
    ('name_literal_window', 0x1018f31c, 16),
    ('name_literal_window', 0x10194944, 16),
    ('name_literal_window', 0x1018de14, 16),
    ('name_literal_window', 0x1018f4a8, 16),
    ('name_literal_window', 0x1018f474, 16),
)
NUMERIC_DATA_WINDOWS = (('fixed_point_scale_literal', 0x1018d988, 8),)
SUFFIX_DATA_WINDOWS = (
    ('script_float_suffix_literal', 0x1018f1cc, 16),
    ('script_fixed_suffix_literal', 0x1018f1d4, 16),
)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def bounded_read(path, maximum):
    with path.open('rb') as stream:
        data = stream.read(maximum + 1)
    if not data or len(data) > maximum:
        raise ValueError(f'empty/oversized input: {path}')
    return data


def integer(value, minimum, maximum):
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError('integer outside evidence boundary')
    return value


def address(value):
    if not isinstance(value, str) or re.fullmatch(r'[0-9a-fA-F]{8}', value) is None:
        raise ValueError('expected an eight-digit PE32 VA')
    return int(value, 16)


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('duplicate JSON key')
        result[key] = value
    return result


def parse_pe(data):
    """Strict bounded PE32/i386 headers; mapping excludes virtual-only tails."""
    bounds(data, 0, 64)
    if data[:2] != b'MZ':
        raise ValueError('not a DOS/PE image')
    pe = u32(data, 60)
    bounds(data, pe, 24)
    if pe < 64 or data[pe:pe + 4] != b'PE\0\0':
        raise ValueError('invalid PE signature/header offset')
    machine, count = struct.unpack_from('<HH', data, pe + 4)
    optional_size = struct.unpack_from('<H', data, pe + 20)[0]
    if machine != 0x14c or not 1 <= count <= 96 or not 96 <= optional_size <= 4096:
        raise ValueError('expected bounded PE32/i386 headers')
    optional = pe + 24
    bounds(data, optional, optional_size)
    if struct.unpack_from('<H', data, optional)[0] != 0x10b:
        raise ValueError('expected PE32 optional header')
    base = u32(data, optional + 28)
    image_size, headers_size = struct.unpack_from('<II', data, optional + 56)
    directory_count = u32(data, optional + 92)
    if base != IMAGE_BASE or not 0 < image_size <= 0x100000000 - base:
        raise ValueError('preferred image base/image bounds mismatch')
    if directory_count > 16 or 96 + directory_count * 8 > optional_size:
        raise ValueError('invalid optional-header directory extent')
    table = optional + optional_size
    bounds(data, table, count * 40)
    if not table + count * 40 <= headers_size <= len(data) or headers_size > image_size:
        raise ValueError('invalid PE header extent')
    sections = []
    for index in range(count):
        offset = table + index * 40
        virtual_size, rva, raw_size, raw_offset = struct.unpack_from('<IIII', data, offset + 8)
        virtual_extent = max(virtual_size, raw_size)
        if virtual_extent and (rva < headers_size or virtual_extent > image_size - rva):
            raise ValueError('section virtual extent exceeds image/overlaps headers')
        if raw_size:
            bounds(data, raw_offset, raw_size)
            if raw_offset < headers_size:
                raise ValueError('section raw extent overlaps headers')
        sections.append({'index': index,
                         'name': data[offset:offset + 8].rstrip(b'\0').decode('ascii'),
                         'virtual_size': virtual_size, 'rva': rva,
                         'raw_size': raw_size, 'raw_offset': raw_offset,
                         'characteristics': u32(data, offset + 36)})
    for field, size_fields in (('rva', ('virtual_size', 'raw_size')), ('raw_offset', ('raw_size',))):
        spans = sorted((s[field], s[field] + max(s[k] for k in size_fields))
                       for s in sections if max(s[k] for k in size_fields))
        if any(low < previous_high for (_, previous_high), (low, _) in zip(spans, spans[1:])):
            raise ValueError('ambiguous/overlapping PE section bounds')
    return {'machine': machine, 'image_base': base, 'image_size': image_size,
            'headers_size': headers_size, 'sections': sections}


def file_span(data, pe, va, size):
    integer(va, pe['image_base'], 0xffffffff)
    integer(size, 1, MAX_BODY)
    rva = va - pe['image_base']
    if size > pe['image_size'] - rva:
        raise ValueError('VA span exceeds PE image')
    candidates = []
    for section in pe['sections']:
        delta = rva - section['rva']
        if 0 <= delta and size <= section['raw_size'] - delta:
            offset = section['raw_offset'] + delta
            bounds(data, offset, size)
            candidates.append((offset, section))
    if len(candidates) != 1:
        raise ValueError(f'VA span is not uniquely section-backed: {va:#x}+{size:#x}')
    return candidates[0]


def source_span(data, pe, low, high, raw=False):
    offset, section = file_span(data, pe, low, high - low)
    source = data[offset:offset + high - low]
    result = {'va_min': f'{low:08x}', 'va_max_inclusive': f'{high - 1:08x}',
              'size': len(source), 'file_offset': offset, 'section_index': section['index'],
              'section_name': section['name'], 'sha256': sha256(source)}
    if raw:
        result['raw_hex'] = source.hex()
    return result


def function_manifest(data, pe, exports, entry):
    machine_path = exports / 'machine' / f'{entry:08x}.jsonl'
    c_path = exports / 'decompiled' / f'{entry:08x}.c'
    machine = bounded_read(machine_path, MAX_MACHINE)
    decompiled = bounded_read(c_path, MAX_C)
    metadata, instructions = None, []
    lines = machine.splitlines()
    if not 2 <= len(lines) <= MAX_RECORDS:
        raise ValueError('machine record count outside evidence boundary')
    for index, line in enumerate(lines):
        if not line or len(line) > MAX_RECORD:
            raise ValueError('empty/oversized machine record')
        row = json.loads(line, object_pairs_hook=unique_object)
        if not isinstance(row, dict):
            raise ValueError('machine record is not an object')
        if row.get('kind') == 'function':
            if index != 0 or metadata is not None or address(row['entry']) != entry:
                raise ValueError('missing/duplicate/unpermitted function metadata')
            if row['program'] != 'acknex.dll':
                raise ValueError('function export program mismatch')
            metadata = row
        elif row.get('kind') == 'instruction':
            va = address(row['address'])
            length = integer(row['length'], 1, 15)
            raw_hex = row['raw_bytes_hex']
            if not isinstance(raw_hex, str) or re.fullmatch(r'[0-9a-fA-F]{' + str(length * 2) + '}', raw_hex) is None:
                raise ValueError('instruction length/raw-byte encoding mismatch')
            offset, _ = file_span(data, pe, va, length)
            if data[offset:offset + length] != bytes.fromhex(raw_hex):
                raise ValueError(f'machine instruction differs from immutable DLL: {va:#x}')
            instructions.append((va, va + length))
        else:
            raise ValueError('unsupported machine record kind')
    if metadata is None or not instructions:
        raise ValueError('missing function/instruction records')
    declared = metadata['body_ranges']
    if not isinstance(declared, list) or not 1 <= len(declared) <= 64:
        raise ValueError('invalid function body-range count')
    ranges = []
    for item in declared:
        if not isinstance(item, dict):
            raise ValueError('invalid body range')
        low, high = address(item['min']), address(item['max']) + 1
        if high <= low:
            raise ValueError('reversed/empty body range')
        file_span(data, pe, low, high - low)
        ranges.append((low, high))
    ranges.sort()
    if any(low < previous_high for (_, previous_high), (low, _) in zip(ranges, ranges[1:])):
        raise ValueError('overlapping function body ranges')
    owned = sum(high - low for low, high in ranges)
    if integer(metadata['body_owned_bytes'], 1, MAX_BODY) != owned:
        raise ValueError('body-owned-byte extent mismatch')
    instructions.sort()
    if entry not in {low for low, _ in instructions}:
        raise ValueError('function entry has no instruction record')
    if any(low < previous_high for (_, previous_high), (low, _) in zip(instructions, instructions[1:])):
        raise ValueError('overlapping/duplicate instruction records')
    for low, high in instructions:
        if sum(start <= low and high <= end for start, end in ranges) != 1:
            raise ValueError(f'instruction outside owned function body: {low:#x}')
    gaps, body_spans, owned_hash = [], [], hashlib.sha256()
    for start, end in ranges:
        body_spans.append(source_span(data, pe, start, end))
        offset, _ = file_span(data, pe, start, end - start)
        owned_hash.update(data[offset:offset + end - start])
        cursor = start
        for low, high in instructions:
            if not start <= low < end:
                continue
            if cursor < low:
                gaps.append(source_span(data, pe, cursor, low, raw=True))
            cursor = high
        if cursor < end:
            gaps.append(source_span(data, pe, cursor, end, raw=True))
    instruction_bytes = sum(high - low for low, high in instructions)
    if instruction_bytes + sum(gap['size'] for gap in gaps) != owned:
        raise ValueError('instruction/gap coverage does not close owned body')
    inter_range_holes = [
        source_span(data, pe, previous_high, low, raw=True)
        for (_, previous_high), (low, _) in zip(ranges, ranges[1:]) if previous_high < low
    ]
    return {'entry': f'{entry:08x}', 'function_metadata': metadata,
            'machine': str(machine_path), 'machine_sha256': sha256(machine),
            'decompiled': str(c_path), 'decompiled_sha256': sha256(decompiled),
            'body_source_spans': body_spans, 'body_owned_bytes': owned,
            'owned_source_sha256': owned_hash.hexdigest(),
            'owned_source_hash_order': 'VA-sorted owned ranges concatenated; excludes inter-range holes',
            'extent_envelope': source_span(data, pe, ranges[0][0], ranges[-1][1]),
            'inter_range_unowned_source_spans': inter_range_holes,
            'envelope_scope': 'Envelope includes separately reported unowned inter-range holes; '
                              'only body_source_spans contribute to owned_source_sha256',
            'instruction_count': len(instructions), 'instruction_source_bytes': instruction_bytes,
            'noninstruction_source_spans': gaps,
            'gap_scope': 'Exact uncovered owned-body bytes only; no type or runtime interpretation'}


def source_boundary_check():
    """Parent-callable synthetic mapping check; contains no original binary bytes."""
    data = bytes(64)
    section = {'index': 0, 'name': 'synthetic', 'rva': 16, 'raw_offset': 8,
               'raw_size': 8, 'virtual_size': 16}
    pe = {'image_base': IMAGE_BASE, 'image_size': 64, 'sections': [section]}
    assert file_span(data, pe, IMAGE_BASE + 16, 8)[0] == 8
    failures = ((IMAGE_BASE + 15, 1), (IMAGE_BASE + 23, 2),
                (IMAGE_BASE + 24, 1), (IMAGE_BASE + 64, 1),
                (IMAGE_BASE + 16, 0), (IMAGE_BASE + 16, -1))
    for va, size in failures:
        try:
            file_span(data, pe, va, size)
        except ValueError:
            continue
        raise AssertionError('invalid/unbacked source span accepted')
    pe['sections'].append(dict(section))
    try:
        file_span(data, pe, IMAGE_BASE + 16, 1)
    except ValueError:
        return
    raise AssertionError('ambiguous mapping accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dll', type=Path, required=True)
    parser.add_argument('--exports', type=Path, required=True,
                        help='directory containing selected machine/ and decompiled/ exports')
    parser.add_argument('--output', type=Path, required=True,
                        help='new JSON path under analysis/ghidra/private-fx-evidence/')
    parser.add_argument('--functions', nargs='+',
                        choices=tuple(f'{entry:08x}' for entry in TARGETS + NUMERIC_TARGETS),
                        default=[f'{entry:08x}' for entry in TARGETS],
                        help='permitted function VAs; defaults to the three engine bindings')
    args = parser.parse_args()
    if len(set(args.functions)) != len(args.functions):
        parser.error('--functions must not contain duplicate VAs')
    selected = tuple(int(entry, 16) for entry in args.functions)
    output = args.output.resolve()
    if not output.is_relative_to(PRIVATE_ROOT.resolve()) or output == PRIVATE_ROOT.resolve():
        raise ValueError('raw evidence output must remain under private-fx-evidence/')
    data = bounded_read(args.dll, MAX_DLL)
    if sha256(data) != ENGINE_SHA256:
        raise ValueError('immutable acknex.dll SHA256 mismatch')
    pe = parse_pe(data)
    functions = [function_manifest(data, pe, args.exports, entry) for entry in selected]
    snapshots = []
    windows = DATA_WINDOWS if any(entry in TARGETS for entry in selected) else ()
    if any(entry in NUMERIC_TARGETS for entry in selected):
        windows += NUMERIC_DATA_WINDOWS
    windows += SUFFIX_DATA_WINDOWS
    for label, va, size in windows:
        snapshot = source_span(data, pe, va, va + size, raw=True)
        snapshot['label'] = label
        snapshots.append(snapshot)
    report = {'schema_version': 1,
              'image': {'path': str(args.dll), 'sha256': ENGINE_SHA256, 'size': len(data), **pe},
              'functions': functions, 'bounded_source_data_snapshots': snapshots,
              'selected_functions': args.functions,
              'scope': 'Static immutable PE source-byte/hash closure for selected permitted functions; '
                       'not runtime execution, shader compilation, visual or behavioral parity. '
                       'Additional exact data/thunk windows are provenance only.'}
    encoded = (json.dumps(report, indent=2, ensure_ascii=True, allow_nan=False) + '\n').encode('utf-8')
    if len(encoded) > MAX_OUTPUT:
        raise ValueError('manifest exceeds output evidence boundary')
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(encoded)


if __name__ == '__main__':
    main()
