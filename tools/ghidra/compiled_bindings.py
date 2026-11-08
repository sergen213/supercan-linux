#!/usr/bin/env python3
"""Extract evidenced compiled-image bindings without linking or executing the image.

All decoded offsets are file offsets, never runtime virtual addresses. Engine targets
are preferred PE VAs. Unknown header tables remain opaque rather than guessed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import xml.etree.ElementTree as ET

from inspect_containers import inspect_pe

IMAGE_SHA256 = '964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d'
ENGINE_SHA256 = '83b39f0e1136b5d4664036f1b5360ece041a51b5c1ab417e4ec82cd8b3bc71d3'
READERS = {
    'imports': ['acknex.dll:100fe1a0', 'acknex.dll:101329b0', 'acknex.dll:101328d0', 'acknex.dll:10132770'],
    'functions': ['acknex.dll:101328d0', 'acknex.dll:100fe2e0'],
    'data_relocations': ['acknex.dll:101328d0'],
    'metadata': ['acknex.dll:100ff2b0', 'acknex.dll:1010e130', 'acknex.dll:100ff860'],
}


def bounds(data, offset, size):
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise ValueError(f'out-of-bounds span: {offset:#x}+{size:#x}')


def u32(data, offset):
    bounds(data, offset, 4)
    return struct.unpack_from('<I', data, offset)[0]


def cstring(data, offset, end):
    bounds(data, offset, end - offset)
    if offset == end:
        raise ValueError('empty string span')
    terminator = data.find(b'\0', offset, end)
    if terminator == -1:
        raise ValueError('unterminated string in consumer boundary')
    # Latin-1 preserves each original byte; it does not assert the original codepage.
    return data[offset:terminator].decode('latin1')


def named_records(data, start, size, data_start, data_size):
    """101328d0: pairs of table-relative name and data-relative slot, zero-name sentinel."""
    bounds(data, start, size)
    end = start + size
    cursor = start
    raw = []
    while True:
        if cursor + 8 > end:
            raise ValueError('named table has no complete sentinel')
        name_offset, slot = struct.unpack_from('<II', data, cursor)
        cursor += 8
        if name_offset == 0:
            break
        if slot > data_size - 4:
            raise ValueError('named slot exceeds data consumer boundary')
        raw.append((cursor - 8, name_offset, slot))
    result = []
    for record_offset, name_offset, slot in raw:
        name_start = start + name_offset
        if name_start < cursor or name_start >= end:
            raise ValueError('name overlaps records or exceeds table')
        result.append(dict(record_offset=record_offset, name_offset=name_offset,
                           name=cstring(data, name_start, end),
                           data_relative_slot=slot, decoded_slot_offset=data_start + slot))
    return result


def pe_readers(path):
    info = inspect_pe(path)
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != ENGINE_SHA256:
        raise ValueError('engine differs from the evidenced registration-table image')
    base = int(info['image_base'], 16)

    def span(va, size=1):
        rva = va - base
        for section in info['sections']:
            delta = rva - section['rva']
            if 0 <= delta and delta + size <= section['raw_size']:
                return section['raw_offset'] + delta, section['raw_offset'] + section['raw_size']
        raise ValueError(f'engine VA has no file-backed span: {va:#x}')

    def read_word(va):
        offset, _ = span(va, 4)
        return u32(data, offset)

    def read_string(va):
        offset, end = span(va)
        return cstring(data, offset, end)

    return read_word, read_string


def registered_targets(engine_path):
    word, string = pe_readers(engine_path)
    result = {}
    record_va = 0x101dee98
    while word(record_va):
        name = string(word(record_va))
        # 10010130 only registers names whose first byte compares greater than 'Z'.
        if ord(name[0]) > ord('Z'):
            result[name] = dict(engine_target=word(record_va + 4), module='acknex.dll',
                                registration_va=record_va,
                                target_source=['acknex.dll:10010130', 'acknex.dll:100ff700'])
        record_va += 16
    # Exact literals/targets in 10010030; '@%d' in 100ff700 forms suffixed names.
    special = [('abs@1', 0x10004940), ('sin@1', 0x100042f0), ('cos@1', 0x10004340),
               ('tan@1', 0x10004390), ('asin@1', 0x10004530), ('acos@1', 0x100045a0),
               ('atan@1', 0x10004610), ('atan2@1', 0x10004650), ('txt_str@1', 0x1000b860),
               ('beep', 0x10007690), ('max', 0x10004a10), ('min', 0x10004a20),
               ('inkey', 0x1000fa00), (string(0x1018dc90), 0x1000fa00), ('inchar', 0x1000fbd0)]
    if string(0x101b09b4) != '@%d' or string(0x1018dc90) != 'wait':
        raise ValueError('special registration literals differ from reader evidence')
    for name, target in special:
        result[name] = dict(engine_target=target, module='acknex.dll',
                            target_source=['acknex.dll:10010030', 'acknex.dll:100ff700'])
    # 10132770 checks these 38 name/pointer pairs after the registered-name map.
    for index in range(38):
        name = string(word(0x101fe5c8 + 8 * index))
        if name not in result:
            target = word(0x101fe5cc + 8 * index)
            result[name] = dict(engine_target=target or None, module='acknex.dll',
                                target_source=['acknex.dll:10132770'],
                                target_note='Zero pointer is not a recovered runtime target' if not target else None)
    return result


def metadata_records(data, start, size, data_start, data_size):
    bounds(data, start, size)
    text = cstring(data, start, start + size)
    if '<!DOCTYPE' in text or '<!ENTITY' in text:
        raise ValueError('unexpected metadata entity declaration')
    root = ET.fromstring(text)
    if root.tag != 'Root' or root.find('VarInfo_Map') is None or root.find('DataChecker') is None:
        raise ValueError('missing evidenced metadata containers')
    variables = []
    for item in root.find('VarInfo_Map'):
        if item.tag != 'VarInfo_Item':
            raise ValueError('unexpected variable metadata record')
        record = {child.tag: child.text or '' for child in item}
        if set(record) != {'Name', 'Type', 'PType', 'Pos', 'Init'}:
            raise ValueError('variable metadata fields differ from observed schema')
        slot = int(record['Pos'], 16)
        if slot >= data_size:
            raise ValueError('variable metadata position exceeds data boundary')
        record.update(data_relative_slot=slot, decoded_slot_offset=data_start + slot,
                      confidence='CONFIRMED', source_reader=READERS['metadata'])
        variables.append(record)
    checker = []
    for item in root.find('DataChecker'):
        slot = int(item.findtext('dwDataPos'), 16)
        if slot > data_size - 4:
            raise ValueError('checker pointer slot exceeds data boundary')
        callbacks = {child.tag: int(child.text, 16)
                     for child in item.find('CheckFunctions/_Functions')}
        checker.append(dict(name=item.findtext('strName'), type=item.findtext('strType'),
                            data_relative_slot=slot, decoded_slot_offset=data_start + slot,
                            callbacks=callbacks, confidence='CONFIRMED',
                            source_reader=['acknex.dll:100ff2b0']))
    aliases = {p.findtext('F'): p.findtext('S')
               for p in root.findall('StructInfo/StrcutNameMap/P')}
    structures = []
    for item in root.findall('StructInfo/Structs/P'):
        fields = []
        for member in item.findall('VarInfo_Map/VarInfo_Item'):
            record = {child.tag: child.text or '' for child in member}
            if set(record) != {'Name', 'Type', 'PType', 'Pos', 'Init'}:
                raise ValueError('structure member fields differ from observed schema')
            if not re.fullmatch(r'[0-9A-Fa-f]{8}', record['Pos']):
                raise ValueError('structure member position is not a literal hexadecimal offset')
            fields.append(record)
        structures.append(dict(F=item.findtext('F'), VarInfo_Map=dict(VarInfo_Item=fields),
                               confidence='CONFIRMED', source_reader=READERS['metadata'],
                               offset_convention='Literal Pos is structure-relative; no sizeof or array count inferred'))
    return variables, checker, aliases, structures


def analyze(image_path, engine_path, exports):
    data = image_path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != IMAGE_SHA256:
        raise ValueError('decoded image differs from the evidenced original')
    bounds(data, 0, 69)
    header = {offset: u32(data, offset) for offset in range(5, 66, 4)}
    for offset in range(5, 62, 8):
        bounds(data, header[offset], header[offset + 4])
    data_start, data_size = header[5], header[9]
    targets = registered_targets(engine_path)
    variables, checker, aliases, structures = metadata_records(data, header[61], header[65], data_start, data_size)
    typed = {(v['Name'], v['data_relative_slot']): v for v in variables}
    bindings = []
    for kind, header_offset in [('import', 21), ('function', 29)]:
        records = named_records(data, header[header_offset], header[header_offset + 4], data_start, data_size)
        if kind == 'function' and header[49] != 16 * len(records):
            raise ValueError('descriptor count does not match the function reader')
        for index, record in enumerate(records):
            record.update(kind=kind, confidence='CONFIRMED', source_reader=READERS[kind + 's'])
            if kind == 'import':
                packed_name = record['name']
                name, delimiter, dynamic = packed_name.partition(';')
                if not delimiter:
                    raise ValueError('import has no resolver semicolon')
                record.update(name=name, packed_name=packed_name, engine_target=None, module=None,
                              target_confidence='UNKNOWN')
                if name in targets:
                    record.update(targets[name])
                    record['target_confidence'] = 'CONFIRMED' if record['engine_target'] is not None else 'UNKNOWN'
                elif dynamic:
                    module, bang, symbol = dynamic.partition('!')
                    if not bang or not module or not symbol:
                        raise ValueError('external import differs from resolver module!symbol grammar')
                    record.update(module=module, export_name=symbol, qualified_target=dynamic,
                                  target_confidence='HIGH CONFIDENCE',
                                  target_note='Exact fallback module!export; registered/plugin overrides remain possible')
                else:
                    record['target_note'] = 'No static registration recovered; plugin resolver may provide target'
            else:
                code_offset = u32(data, record['decoded_slot_offset'])
                if code_offset >= header[17]:
                    raise ValueError('function pointer exceeds code boundary')
                record.update(code_relative_offset=code_offset,
                              decoded_target_offset=header[13] + code_offset,
                              relocation='*slot += runtime_image_base + header[0x0d]')
                descriptor = header[45] + 16 * index
                if descriptor + 16 > header[45] + header[49]:
                    raise ValueError('function descriptor exceeds table boundary')
                extent, argument_bytes, frame_bytes, unknown_word = struct.unpack_from('<IIII', data, descriptor)
                record.update(descriptor_offset=descriptor, code_extent_inclusive=extent,
                              incoming_argument_bytes=argument_bytes, local_frame_bytes=frame_bytes,
                              descriptor_unknown_word=unknown_word,
                              descriptor_source=['acknex.dll:100fe1c0', 'acknex.dll:1000fa00',
                                                 'acknex.dll:100171e0'])
            variable = typed.get((record['name'], record['data_relative_slot']))
            if variable:
                record.update(type=variable['Type'], pointed_type=variable['PType'])
            bindings.append(record)
    occupied = {(b['name'], b['data_relative_slot']) for b in bindings}
    for variable in variables:
        if not variable['Name'].startswith('@') and (variable['Name'], variable['data_relative_slot']) not in occupied:
            bindings.append(dict(kind='data_symbol', name=variable['Name'], type=variable['Type'],
                                 pointed_type=variable['PType'], data_relative_slot=variable['data_relative_slot'],
                                 decoded_slot_offset=variable['decoded_slot_offset'], engine_target=None,
                                 module=None, confidence='CONFIRMED', source_reader=READERS['metadata'],
                                 scope_note='Named original data metadata; scope is not inferred from its name'))
    relocation_size = header[57]
    if relocation_size % 4:
        raise ValueError('data relocation table length is not a multiple of four')
    relocations = []
    for offset in range(header[53], header[53] + relocation_size, 4):
        slot = u32(data, offset)
        if slot >= data_size:
            relocations.append(dict(record_offset=offset, data_relative_slot=slot, skipped_by_reader=True))
            continue
        if slot > data_size - 4:
            raise ValueError('relocation write straddles data boundary')
        relocations.append(dict(record_offset=offset, data_relative_slot=slot,
                                decoded_slot_offset=data_start + slot, original_value=u32(data, data_start + slot),
                                relocation='*slot += runtime_image_base + header[5]', confidence='CONFIRMED',
                                source_reader=READERS['data_relocations']))
    by_slot = {}
    for binding in bindings:
        by_slot.setdefault(binding['decoded_slot_offset'], []).append(binding)
    by_label = {}
    for binding in bindings:
        # Exact ApplyCompiledBindings.java sanitizer; distinct names can collide.
        label = 'original_' + binding['kind'] + '_' + re.sub(r'[^A-Za-z0-9_]', '_', binding['name'])
        by_label.setdefault(label, set()).add(binding['decoded_slot_offset'])
    callers = {}
    for address in ('005bb0bd', '0059a563', '0040af48'):
        path = exports / 'supercan-overlay.bin' / 'decompiled' / (address + '.c')
        text = path.read_text()
        slots = {int(m, 16) for m in re.findall(r'DAT_([0-9A-Fa-f]{8})', text)}
        label_references = {}
        for label in set(re.findall(r'\boriginal_[A-Za-z0-9_]+\b', text)):
            candidates = by_label.get(label)
            if candidates:
                label_references[label] = sorted(candidates)
                slots.update(candidates)
        callers[address] = [dict(decoded_slot_offset=slot, kind=b['kind'], name=b['name'],
                                 engine_target=b.get('engine_target'), module=b.get('module'),
                                 label_references=[dict(label=label, candidate_slots=candidates,
                                                        ambiguous=len(candidates) > 1)
                                                   for label, candidates in sorted(label_references.items())
                                                   if slot in candidates],
                                 evidence='Existing decompiler DAT/address or exact applied-label reference; '
                                          'ambiguous labels retain every candidate; not every reference is a call')
                            for slot in sorted(slots) for b in by_slot.get(slot, [])]
    return dict(schema_version=1, image=dict(path=str(image_path), sha256=digest, size=len(data)),
                engine=dict(path=str(engine_path), sha256=ENGINE_SHA256),
                address_conventions=dict(decoded='Unrelocated image file offset; synthetic Ghidra base zero',
                                         data='runtime image base + header[5] + data_relative_slot',
                                         engine='Preferred PE virtual address, not observed runtime address'),
                header_fields={str(k): v for k, v in header.items()}, source_readers=READERS,
                bindings=bindings, data_relocations=relocations, metadata_variables=variables,
                metadata_checker=checker, metadata_type_aliases=aliases, caller_references=callers,
                metadata_structures=structures,
                slot_collisions=[dict(decoded_slot_offset=slot,
                                      bindings=[dict(kind=b['kind'], name=b['name'], type=b.get('type')) for b in rows],
                                      confidence='CONFIRMED', note='Keep every record; do not silently choose a label')
                                 for slot, rows in by_slot.items() if len(rows) > 1],
                opaque_tables=[dict(header_offset=o, decoded_offset=header[o], size=header[o + 4],
                                    confidence='UNKNOWN', note='No concrete consumer/schema established; not parsed')
                               for o in (37,)],
                caveats=['Raw serialized metadata bytes are preserved with Latin-1, not claimed as original codepage',
                         'VarInfo includes compiler constants; entries are not all script globals',
                         'Unresolved imports remain unresolved; no game/engine code is executed',
                         'Original image and engine bytes are never patched'])


def consumer_boundary_check():
    """One synthetic check: exact sentinel/string/data boundaries and rejected truncation."""
    valid = struct.pack('<IIII', 16, 0, 0, 0) + b'wait;\0'
    records = named_records(valid, 0, len(valid), 0x45, 4)
    assert records[0]['name'] == 'wait;' and records[0]['decoded_slot_offset'] == 0x45
    for invalid, size, data_size in [(valid[:-1], len(valid) - 1, 4),
                                     (valid, 15, 4), (valid, len(valid), 3)]:
        try:
            named_records(invalid, 0, size, 0x45, data_size)
        except ValueError:
            continue
        raise AssertionError('consumer accepted a malformed boundary')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', type=Path, default=Path('analysis/assets/supercan-overlay.bin'))
    parser.add_argument('--engine', type=Path, default=Path('Suepercan_Win_TR_pre-installed/SuperCan/Game/acknex.dll'))
    parser.add_argument('--exports', type=Path, default=Path('analysis/ghidra/exports'))
    parser.add_argument('--output', type=Path, default=Path('analysis/ghidra/compiled-bindings.json'))
    parser.add_argument('--check', action='store_true', help='Only exercise the synthetic consumer-boundary check')
    args = parser.parse_args()
    if args.check:
        consumer_boundary_check()
        return
    output_path = args.output.resolve()
    analysis_path = Path('analysis').resolve()
    if not output_path.is_relative_to(analysis_path) or output_path in (args.image.resolve(), args.engine.resolve()):
        raise ValueError('output must be derived JSON under analysis/, not a source image')
    if output_path.exists() and (output_path.samefile(args.image) or output_path.samefile(args.engine)):
        raise ValueError('output aliases an immutable source')
    report = analyze(args.image, args.engine, args.exports)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=True) + '\n')


if __name__ == '__main__':
    main()
