#!/usr/bin/env python3
"""Parent-only immutable source-byte/metadata/machine evidence check for FX closure."""
import argparse
import hashlib
import json
from pathlib import Path

IMAGE_SHA = '964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d'
IMAGE_SIZE = 10645504
TARGETS = {'GL_texture_define': 0x317eb4, 'BR_material_load': 0x31e178, 'Game_Effect_MainCtrl': 0x2d8138}
TARGETS.update(sc_setup=0x2b9fcd, sc_loop=0x2ba357, sc_ppAdd=0x2b6070, sc_ppRemove=0x2b64fd)
TARGETS.update(sc_setupDepth=0x2b439c, sc_setupDOF=0x2b4b36, sc_setupHDR=0x2b2362,
               sc_dof=0x2b421a, sc_hdr=0x2b20ad, sc_reset=0x2bcc1b,
               PP_Anaglyph_add=0x2b67d7, PP_Anaglyph_remove=0x2b70a1,
               sc_mtlEvent_depth=0x2b1bc9)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--image', type=Path, default=Path('analysis/assets/supercan-overlay.bin'))
    ap.add_argument('--bindings', type=Path, default=Path('analysis/ghidra/compiled-bindings.json'))
    ap.add_argument('--exports', type=Path, required=True, help='directory containing machine/ and decompiled/')
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--functions', nargs='+', choices=tuple(TARGETS),
                    default=['GL_texture_define', 'BR_material_load', 'Game_Effect_MainCtrl'])
    args = ap.parse_args()
    if args.image.stat().st_size != IMAGE_SIZE:
        raise ValueError('immutable image size mismatch')
    image = args.image.read_bytes()
    if hashlib.sha256(image).hexdigest() != IMAGE_SHA:
        raise ValueError('immutable image SHA mismatch')
    bindings = json.loads(args.bindings.read_text())
    if bindings['image']['sha256'] != IMAGE_SHA:
        raise ValueError('binding image SHA mismatch')
    functions = []
    for name in args.functions:
        entry = TARGETS[name]
        matches = [b for b in bindings['bindings'] if b['name'] == name and b['kind'] == 'function']
        if len(matches) != 1:
            raise ValueError(f'missing/ambiguous function binding: {name}')
        binding = matches[0]
        extent = binding['code_extent_inclusive']
        if binding['decoded_target_offset'] != entry or extent > len(image) - entry:
            raise ValueError(f'function descriptor extent mismatch: {name}')
        machine = args.exports / 'machine' / f'{entry:08x}.jsonl'
        decompiled = args.exports / 'decompiled' / f'{entry:08x}.c'
        if machine.stat().st_size > 32 * 1024 * 1024 or decompiled.stat().st_size > 16 * 1024 * 1024:
            raise ValueError('export exceeds evidence boundary')
        instruction_count, source_bytes = 0, 0
        instruction_extents = []
        with machine.open() as stream:
            for line in stream:
                if len(line) > 1024 * 1024:
                    raise ValueError('oversized machine record')
                row = json.loads(line)
                if row['kind'] != 'instruction':
                    continue
                offset = int(row['address'], 16)
                raw = bytes.fromhex(row['raw_bytes_hex'])
                if offset < 0 or len(raw) > len(image) - offset or image[offset:offset + len(raw)] != raw:
                    raise ValueError(f'machine evidence changes original bytes: {offset:#x}')
                instruction_count += 1
                source_bytes += len(raw)
                instruction_extents.append((offset, offset + len(raw)))
        gaps, cursor = [], entry
        for low, high in sorted(instruction_extents):
            if low < entry or high > entry + extent:
                continue
            if low > cursor:
                gaps.append({'offset': cursor, 'size': low - cursor, 'raw_hex': image[cursor:low].hex()})
            cursor = max(cursor, high)
        if cursor < entry + extent:
            gaps.append({'offset': cursor, 'size': entry + extent - cursor,
                         'raw_hex': image[cursor:entry + extent].hex()})
        functions.append({'name': name, 'entry': entry, 'binding': binding,
            'descriptor_extent': extent, 'source_sha256': hashlib.sha256(image[entry:entry + extent]).hexdigest(),
            'machine': str(machine), 'machine_sha256': digest(machine), 'decompiled': str(decompiled),
            'decompiled_sha256': digest(decompiled), 'instruction_count': instruction_count,
            'instruction_source_bytes': source_bytes, 'noninstruction_source_spans': gaps,
            'gap_scope': 'Exact uncovered descriptor bytes, including inline constants; type interpretation needs machine consumers'})
    materials = [v for v in bindings['metadata_variables']
                 if v['Type'] == 'STRUCT@10' or (v['Type'] == 'POINTER' and v['PType'] == 'STRUCT@10')]
    texts = [v for v in bindings['metadata_variables'] if '.fxo' in v['Init'].lower()]
    by_name = {v['Name']: v for v in bindings['metadata_variables']}
    string_descriptors = []
    for text in texts:
        if text['Name'].startswith('@const_'):
            descriptor = by_name.get('@const_' + f'{int(text["Name"][7:]) + 1:05d}')
            if descriptor and descriptor['Type'] == 'STRUCT@6':
                # Adjacency nominates a descriptor for inspection only; selector
                # instructions, not numbering, prove the authored table slot.
                string_descriptors.append(descriptor)
    slots = {v['data_relative_slot'] for v in materials + texts + string_descriptors}
    snapshots = []
    for item in materials + texts + string_descriptors:
        offset = item['decoded_slot_offset']
        if offset < 0 or offset + 32 > len(image):
            raise ValueError('metadata source snapshot outside immutable image')
        snapshots.append({'metadata': item, 'bytes32_hex': image[offset:offset + 32].hex()})
    relocation_rows = [r for r in bindings['data_relocations'] if r['data_relative_slot'] in slots
                       or r['original_value'] in slots]
    out = {'schema_version': 1, 'image': {'path': str(args.image), 'sha256': IMAGE_SHA, 'size': len(image)},
           'bindings': {'path': str(args.bindings), 'sha256': digest(args.bindings)}, 'functions': functions,
           'scope': 'Static original source bytes; not executed live engine/material state'}
    out.update(material_and_fx_source_snapshots=snapshots,
               relevant_original_data_relocations=relocation_rows,
               structure_layouts=[s for s in bindings['metadata_structures'] if s['F'] in ('STRUCT@6', 'STRUCT@10')],
               material_checker_records=[c for c in bindings['metadata_checker'] if c['type'] == 'MATERIAL'],
               snapshot_scope='32-byte provenance windows, not inferred structure sizeof or effect-table indices')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, indent=2) + '\n')


if __name__ == '__main__':
    main()
