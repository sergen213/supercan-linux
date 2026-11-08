#!/usr/bin/env python3
"""Private bounded authored mat_*.pak inventory, never a runtime entity loader.

Source: original level_metarials_apply0032b9fb reads key plus46 numbers into
ENTITY.skill[48..93] only for a resolved entity. file_var_read1000ade0 scans
binary32, applies sign-dependent source bias, stores binary32, scales1024 and
truncates. Exact source constants/instructions are in original-camera-path-contract.
"""
import argparse
from decimal import Decimal, InvalidOperation
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import re
import struct

MAX_FILE = 64 * 1024 * 1024
MAX_RECORDS = 100000
BIAS_BITS = '000000e04d62403f'
BIAS = Fraction.from_float(struct.unpack('<d', bytes.fromhex(BIAS_BITS))[0])
NUMBER = re.compile(rb'[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eEdD][+-]?[0-9]+)?\Z')


def binary32(value):
    """Round exact rational to IEEE binary32 nearest-even without double-rounding."""
    negative = value < 0
    value = abs(value)
    if not value:
        return 0, Fraction(0)
    n, d = value.numerator, value.denominator
    exponent = n.bit_length() - d.bit_length()
    if (n < (d << exponent)) if exponent >= 0 else ((n << -exponent) < d):
        exponent -= 1
    shift = 149 if exponent < -126 else 23 - exponent
    scaled_n, scaled_d = (n << shift, d) if shift >= 0 else (n, d << -shift)
    mantissa, remainder = divmod(scaled_n, scaled_d)
    if 2 * remainder > scaled_d or (2 * remainder == scaled_d and mantissa & 1):
        mantissa += 1
    if exponent < -126:
        bits = mantissa
    else:
        if mantissa == 1 << 24:
            mantissa >>= 1
            exponent += 1
        if exponent > 127:
            raise ValueError('decimal scan overflows binary32; original converter input state must be supplied')
        bits = ((exponent + 127) << 23) | (mantissa - (1 << 23))
    bits |= int(negative) << 31
    floating = struct.unpack('<f', struct.pack('<I', bits))[0]
    return bits, Fraction.from_float(floating)


def numeric(token):
    if len(token) > 256 or not NUMBER.fullmatch(token):
        raise ValueError('not a complete bounded numeric lexeme; original unchecked fscanf is not a zero fallback')
    try:
        decimal = Decimal(token.decode('ascii').replace('d', 'e').replace('D', 'E'))
    except InvalidOperation as exc:
        raise ValueError('invalid numeric lexeme') from exc
    if abs(decimal.adjusted()) > 4096:
        raise ValueError('decimal exponent exceeds analysis input boundary')
    parsed_bits, parsed = binary32(Fraction(decimal))
    if decimal.is_zero() and decimal.is_signed():
        parsed_bits = 0x80000000
    adjusted_bits, adjusted = binary32(parsed + BIAS if parsed >= 0 else parsed - BIAS)
    raw = int(adjusted * 1024)
    if not -(1 << 31) <= raw < (1 << 31):
        raise ValueError('original converter overflow/FP state requires explicit input boundary')
    return {'lexeme': token.decode('ascii'), 'parsed_binary32_bits': parsed_bits,
            'adjusted_binary32_bits': adjusted_bits, 'raw_q10': raw}


def table(data):
    if len(data) > MAX_FILE:
        raise ValueError('material source exceeds size boundary')
    tokens = re.finditer(rb'\S+', data)
    rows = []
    for key in tokens:
        if len(rows) >= MAX_RECORDS or len(key.group()) > 4096:
            raise ValueError('material record/key exceeds boundary')
        skills = []
        for index in range(48, 94):
            token = next(tokens, None)
            if token is None:
                raise ValueError(f'truncated46-value row at {key.start():#x}, skill{index}')
            value = numeric(token.group())
            value.update(skill_index=index, source_offset=token.start())
            skills.append(value)
        name = key.group().decode('latin1')
        rows.append({'ordinal': len(rows), 'source_offset': key.start(), 'key': name,
                     'entity_lookup': 'ent_for_file' if '.mdl' in name.lower() else 'ent_for_name',
                     'skills_ordered': skills})
    return rows


def selfcheck():
    assert numeric(b'0')['raw_q10'] == 0
    assert numeric(b'1')['raw_q10'] == 1024
    assert numeric(b'-1')['raw_q10'] == -1024
    assert numeric(b'0.001')['raw_q10'] == 1
    assert len(table(b'test.mdl ' + b'0 ' * 46)[0]['skills_ordered']) == 46
    try:
        table(b'test.mdl 1')
    except ValueError:
        pass
    else:
        raise AssertionError('truncated source accepted')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--manifest', type=Path, default=Path('analysis/assets/engine-extraction.json'))
    ap.add_argument('--member-root', type=Path, default=Path('analysis/assets/engine-members'))
    ap.add_argument('--output', type=Path)
    ap.add_argument('--selfcheck', action='store_true')
    args = ap.parse_args()
    if args.selfcheck:
        selfcheck()
        return
    if args.output is None:
        ap.error('--output is required')
    manifest = json.loads(args.manifest.read_text())
    tables = []
    for archive in manifest['archives']:
        if Path(archive['source']).stem != 'editor_v0':
            continue
        for member in archive['members']:
            name = member['name']
            if not name.startswith('mat_') or not name.endswith('.pak'):
                continue
            if Path(name).name != name:
                raise ValueError('manifest material member escapes archive directory')
            path = args.member_root / 'editor_v0' / name
            if path.stat().st_size > MAX_FILE:
                raise ValueError('source exceeds analysis size boundary')
            data = path.read_bytes()
            if len(data) != member['unpacked'] or hashlib.sha256(data).hexdigest() != member['sha256']:
                raise ValueError(f'immutable member identity mismatch: {name}')
            try:
                rows = table(data)
            except ValueError as exc:
                raise ValueError(f'{name}: {exc}') from exc
            tables.append({'member': name, 'member_sha256': member['sha256'], 'size': len(data),
                           'archive_source': archive['source'], 'archive_sha256': archive['sha256'],
                           'stored_offset': member['offset'], 'stored_size': member['stored'], 'records_ordered': rows})
    if len(tables) != 13:
        raise ValueError(f'expected13 original material tables, found{len(tables)}')
    out = {'schema_version': 1, 'tables': tables, 'table_count': len(tables),
           'numeric_source': 'analysis/ghidra/original-camera-path-contract.json:numeric_file.numeric_parse',
           'bias_binary64_hex': BIAS_BITS,
           'numeric_environment': 'Source binary32 nearest-even staging and in-range CRT truncation; live engine FP mode remains unobserved',
           'runtime_boundary': 'Declared complete rows only. Actual loader consumes46 numbers only after entity resolution; missing entity does not consume a row as this inventory does.',
           'claim': 'Authored source graph/skill values, not live MATERIAL creation or frame execution'}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, indent=2) + '\n')


if __name__ == '__main__':
    main()
