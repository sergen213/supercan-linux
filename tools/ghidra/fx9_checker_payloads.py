#!/usr/bin/env python3
"""Parent-only bounded original XML checker payload inventory; no engine calls."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import xml.etree.ElementTree as ET

from compiled_bindings import bounds, cstring, metadata_records

SHA = '964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d'
SIZE = 10645504


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--image', type=Path, default=Path('analysis/assets/supercan-overlay.bin'))
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    if args.image.stat().st_size != SIZE:
        raise ValueError('immutable image size mismatch')
    data = args.image.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA:
        raise ValueError('immutable image SHA mismatch')
    data_start, data_size = struct.unpack_from('<II', data, 5)
    start, size = struct.unpack_from('<II', data, 61)
    # Reuse repository reader to validate original metadata schema and extents.
    metadata_records(data, start, size, data_start, data_size)
    bounds(data, start, size)
    text = cstring(data, start, start + size)
    if '<!DOCTYPE' in text or '<!ENTITY' in text:
        raise ValueError('metadata entity declarations forbidden')
    root = ET.fromstring(text)
    budget = 100000
    def node(element, depth=0):
        nonlocal budget
        budget -= 1
        if depth > 64 or budget < 0:
            raise ValueError('checker tree exceeds bounded depth/count')
        return {'tag': element.tag, 'attributes': dict(element.attrib), 'text': element.text,
                'tail': element.tail, 'children': [node(child, depth + 1) for child in element]}
    records = []
    for ordinal, element in enumerate(root.find('DataChecker')):
        if element.findtext('strType') in ('STRING', 'MATERIAL'):
            records.append({'ordinal': ordinal, 'name': element.findtext('strName'),
                            'type': element.findtext('strType'), 'tree': node(element)})
    out = {'schema_version': 1, 'image': {'path': str(args.image), 'sha256': SHA, 'size': SIZE},
           'metadata': {'offset': start, 'declared_size': size,
                        'source_span_sha256': hashlib.sha256(data[start:start + size]).hexdigest()},
           'checker_records_ordered': records,
           'scope': 'Full parsed checker tree and ordering, not guessed runtime initializer callbacks; all previously omitted children retained'}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, indent=2) + '\n')


if __name__ == '__main__':
    main()
