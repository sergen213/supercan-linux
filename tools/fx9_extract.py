#!/usr/bin/env python3
"""Private, device-free FEFF0901 inventory. Never redistributes original payloads.

Independent implementation of binary layout facts documented by Wine effect.c
(d3dx_parse_effect*, d3dx_parse_resource), revision
63f62f7cd6964f544b08ae191d6a3d08fc8e5925. Reference is LGPL-2.1-or-later;
no Wine implementation is included or linked. Bytecode decoder cites its own
primary sources. Output belongs under ignored analysis/ghidra/private-fx-evidence.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from fx9_bytecode import decode_bytecode

SOURCE = 'https://github.com/wine-mirror/wine/blob/63f62f7cd6964f544b08ae191d6a3d08fc8e5925/dlls/d3dx9_36/effect.c'
MAX_FILE = 64 * 1024 * 1024
MAX_NODES = 1_000_000
U32_MAX = 0xffffffff
TYPES = 'VOID BOOL INT FLOAT STRING TEXTURE TEXTURE1D TEXTURE2D TEXTURE3D TEXTURECUBE SAMPLER SAMPLER1D SAMPLER2D SAMPLER3D SAMPLERCUBE PIXELSHADER VERTEXSHADER PIXELFRAGMENT VERTEXFRAGMENT UNSUPPORTED'.split()
CLASSES = 'SCALAR VECTOR MATRIX_ROWS MATRIX_COLUMNS OBJECT STRUCT'.split()
# These are effect operation table indices, NOT D3DRS values.
RENDER = '''ZENABLE FILLMODE SHADEMODE ZWRITEENABLE ALPHATESTENABLE LASTPIXEL SRCBLEND DESTBLEND CULLMODE ZFUNC ALPHAREF ALPHAFUNC DITHERENABLE ALPHABLENDENABLE FOGENABLE SPECULARENABLE FOGCOLOR FOGTABLEMODE FOGSTART FOGEND FOGDENSITY RANGEFOGENABLE STENCILENABLE STENCILFAIL STENCILZFAIL STENCILPASS STENCILFUNC STENCILREF STENCILMASK STENCILWRITEMASK TEXTUREFACTOR WRAP0 WRAP1 WRAP2 WRAP3 WRAP4 WRAP5 WRAP6 WRAP7 WRAP8 WRAP9 WRAP10 WRAP11 WRAP12 WRAP13 WRAP14 WRAP15 CLIPPING LIGHTING AMBIENT FOGVERTEXMODE COLORVERTEX LOCALVIEWER NORMALIZENORMALS DIFFUSEMATERIALSOURCE SPECULARMATERIALSOURCE AMBIENTMATERIALSOURCE EMISSIVEMATERIALSOURCE VERTEXBLEND CLIPPLANEENABLE POINTSIZE POINTSIZE_MIN POINTSIZE_MAX POINTSPRITEENABLE POINTSCALEENABLE POINTSCALE_A POINTSCALE_B POINTSCALE_C MULTISAMPLEANTIALIAS MULTISAMPLEMASK PATCHEDGESTYLE DEBUGMONITORTOKEN INDEXEDVERTEXBLENDENABLE COLORWRITEENABLE TWEENFACTOR BLENDOP POSITIONDEGREE NORMALDEGREE SCISSORTESTENABLE SLOPESCALEDEPTHBIAS ANTIALIASEDLINEENABLE MINTESSELLATIONLEVEL MAXTESSELLATIONLEVEL ADAPTIVETESS_X ADAPTIVETESS_Y ADAPTIVETESS_Z ADAPTIVETESS_W ENABLEADAPTIVETESSELLATION TWOSIDEDSTENCILMODE CCW_STENCILFAIL CCW_STENCILZFAIL CCW_STENCILPASS CCW_STENCILFUNC COLORWRITEENABLE1 COLORWRITEENABLE2 COLORWRITEENABLE3 BLENDFACTOR SRGBWRITEENABLE DEPTHBIAS SEPARATEALPHABLENDENABLE SRCBLENDALPHA DESTBLENDALPHA BLENDOPALPHA'''.split()
STAGE = '''COLOROP COLORARG0 COLORARG1 COLORARG2 ALPHAOP ALPHAARG0 ALPHAARG1 ALPHAARG2 RESULTARG BUMPENVMAT00 BUMPENVMAT01 BUMPENVMAT10 BUMPENVMAT11 TEXCOORDINDEX BUMPENVLSCALE BUMPENVLOFFSET TEXTURETRANSFORMFLAGS CONSTANT'''.split()
OTHER = '''NPatchMode FVF D3DTS_PROJECTION D3DTS_VIEW D3DTS_WORLD D3DTS_TEXTURE0 MaterialDiffuse MaterialAmbient MaterialSpecular MaterialEmissive MaterialPower LightType LightDiffuse LightSpecular LightAmbient LightPosition LightDirection LightRange LightFallOff LightAttenuation0 LightAttenuation1 LightAttenuation2 LightTheta LightPhi LightEnable Vertexshader Pixelshader VertexShaderConstantF VertexShaderConstantB VertexShaderConstantI VertexShaderConstant VertexShaderConstant1 VertexShaderConstant2 VertexShaderConstant3 VertexShaderConstant4 PixelShaderConstantF PixelShaderConstantB PixelShaderConstantI PixelShaderConstant PixelShaderConstant1 PixelShaderConstant2 PixelShaderConstant3 PixelShaderConstant4 Texture AddressU AddressV AddressW BorderColor MagFilter MinFilter MipFilter MipMapLodBias MaxMipLevel MaxAnisotropy SRGBTexture ElementIndex DMapOffset Sampler'''.split()
STATES = ['D3DRS_' + x for x in RENDER] + ['D3DTSS_' + x for x in STAGE] + OTHER


class InvalidFx(ValueError):
    pass


class Cursor:
    def __init__(self, reader, offset):
        self.reader, self.offset = reader, offset

    def words(self, count):
        self.reader.extent(self.offset, count * 4)
        result = struct.unpack_from('<' + 'I' * count, self.reader.data, self.offset)
        self.offset += count * 4
        return result

    def word(self):
        return self.words(1)[0]


class Effect:
    def __init__(self, data):
        if len(data) > MAX_FILE:
            raise InvalidFx('input exceeds 64 MiB boundary')
        self.data = data
        self.nodes = 0
        self.objects = {}
        self.object_refs = []
        self.symbols = {}
        self.states = []
        self.resources = []
        self.payloads = []
        self.object_count = 0

    def extent(self, offset, size):
        if offset < 0 or size < 0 or offset > len(self.data) or size > len(self.data) - offset:
            raise InvalidFx(f'extent outside input: offset={offset:#x}, size={size:#x}')

    def count(self, value, minimum=4, cursor=None):
        remaining = len(self.data) - (cursor.offset if cursor else 0)
        if value > MAX_NODES or value > remaining // minimum:
            raise InvalidFx(f'count {value} exceeds bounded record extent')
        return value

    def node(self):
        self.nodes += 1
        if self.nodes > MAX_NODES:
            raise InvalidFx('expanded graph exceeds node boundary')

    def relative(self, offset):
        self.extent(8 + offset, 0)
        return 8 + offset

    def name(self, offset):
        cur = Cursor(self, self.relative(offset))
        size = cur.word()
        self.extent(cur.offset, size)
        raw = self.data[cur.offset:cur.offset + size]
        if size and b'\0' not in raw:
            raise InvalidFx(f'name has no bounded NUL at {cur.offset:#x}')
        return {'offset': cur.offset, 'size': size, 'text': raw.split(b'\0', 1)[0].decode('latin1') if size else None, 'hex': raw.hex()}

    def typedef(self, cur, depth=0):
        self.node()
        if depth > 64:
            raise InvalidFx('typedef nesting exceeds 64')
        start = cur.offset
        typ, cls, name, semantic, elements = cur.words(5)
        if typ >= len(TYPES) or cls >= len(CLASSES):
            raise InvalidFx(f'unknown typedef type/class {typ}/{cls} at {start:#x}')
        self.count(elements)
        t = dict(offset=start, type=typ, type_name=TYPES[typ], class_id=cls,
                 class_name=CLASSES[cls], name=self.name(name), semantic=self.name(semantic), elements=elements)
        if cls in (0, 1, 2, 3):
            a, b = cur.words(2)
            rows, columns = (b, a) if cls == 1 else (a, b)
            if rows > 4 or columns > 4 or not rows or not columns:
                raise InvalidFx(f'invalid numeric dimensions {rows}/{columns} at {start:#x}')
            t.update(rows=rows, columns=columns, storage_bytes=4 * rows * columns)
        elif cls == 5:
            members = self.count(cur.word(), 20, cur)
            t['members'] = [self.typedef(cur, depth + 1) for _ in range(members)]
            t['storage_bytes'] = sum(x['storage_bytes'] for x in t['members'])
        else:
            if typ not in range(4, 17):
                raise InvalidFx(f'unsupported object type {typ} at {start:#x}')
            t['storage_bytes'] = 0 if typ in range(10, 15) else 4
        if elements:
            t['element_storage_bytes'] = t['storage_bytes']
            t['storage_bytes'] *= elements
        if t['storage_bytes'] > MAX_FILE:
            raise InvalidFx('type storage extent exceeds boundary')
        t['end_offset'] = cur.offset
        return t

    def value(self, t, cur, path, depth=0, numeric_base=None):
        self.node()
        if depth > 64:
            raise InvalidFx('value nesting exceeds 64')
        start = cur.offset
        if numeric_base is None:
            numeric_base = start
        if t['class_id'] <= 3 or t['class_id'] == 5:
            self.extent(numeric_base, t['storage_bytes'])
        elif t['elements']:
            self.extent(cur.offset, t['elements'] * 4)
        if t['elements'] > MAX_NODES - self.nodes:
            raise InvalidFx('array expansion exceeds remaining node boundary')
        if t['elements']:
            child = dict(t, elements=0, storage_bytes=t['element_storage_bytes'])
            return {'offset': start, 'elements': [self.value(child, cur, f'{path}[{i}]', depth + 1,
                numeric_base + i * child['storage_bytes']) for i in range(t['elements'])]}
        cls, typ = t['class_id'], t['type']
        if cls <= 3:
            size = t['storage_bytes']
            self.extent(numeric_base, size)
            words = struct.unpack_from('<' + 'I' * (size // 4), self.data, numeric_base)
            # Numeric defaults are copied as a contiguous block; effect.c's
            # object/sampler parsing cursor does not advance over numeric values.
            return {'offset': numeric_base, 'size': size, 'words': list(words)}
        if cls == 5:
            values, position = [], numeric_base
            for member in t['members']:
                values.append(self.value(member, cur, path + '.' + (member['name']['text'] or ''), depth + 1, position))
                position += member['storage_bytes']
            return {'offset': start, 'members': values}
        if typ in range(10, 15):
            n = self.count(cur.word(), 16, cur)
            return {'offset': start, 'states': [self.state(cur, f'{path}/sampler/{i}') for i in range(n)]}
        object_id = cur.word()
        if object_id >= self.object_count:
            raise InvalidFx(f'object id {object_id} outside {self.object_count} at {start:#x}')
        self.object_refs.append({'object_id': object_id, 'path': path, 'type': typ})
        return {'offset': start, 'object_id': object_id}

    def parameter(self, cur, path, annotation=False):
        self.node()
        start = cur.offset
        type_offset, value_offset = cur.words(2)
        flags, annotations = (0, 0) if annotation else cur.words(2)
        self.count(annotations, 8, cur)
        t = self.typedef(Cursor(self, self.relative(type_offset)))
        value = self.value(t, Cursor(self, self.relative(value_offset)), path)
        return {'offset': start, 'flags': flags, 'typedef': t, 'value': value,
                'annotations': [self.parameter(cur, f'{path}@{i}', True) for i in range(annotations)]}

    def state(self, cur, path):
        self.node()
        start = cur.offset
        op, index, type_offset, value_offset = cur.words(4)
        if op >= len(STATES):
            raise InvalidFx(f'unknown effect state operation {op:#x} at {start:#x}')
        if len(getattr(self, '_active_states', ())) >= 64 or start in getattr(self, '_active_states', ()):
            raise InvalidFx(f'recursive sampler/state value at {start:#x}')
        if not hasattr(self, '_active_states'):
            self._active_states = set()
        self._active_states.add(start)
        try:
            t = self.typedef(Cursor(self, self.relative(type_offset)))
            state = {'offset': start, 'path': path, 'operation': op, 'operation_name': STATES[op], 'index': index,
                     'typedef': t, 'value': self.value(t, Cursor(self, self.relative(value_offset)), path), 'binding': 'constant'}
        finally:
            self._active_states.remove(start)
        self.states.append(state)
        return state

    def pass_or_technique(self, cur, path, technique):
        self.node()
        start = cur.offset
        name, annotation_count, record_count = cur.words(3)
        self.count(annotation_count, 8, cur)
        self.count(record_count, 12 if technique else 16, cur)
        out = {'offset': start, 'name': self.name(name),
               'annotations': [self.parameter(cur, f'{path}@{i}', True) for i in range(annotation_count)]}
        if technique:
            out['passes'] = [self.pass_or_technique(cur, f'{path}/pass/{i}', False) for i in range(record_count)]
        else:
            out['states'] = [self.state(cur, f'{path}/state/{i}') for i in range(record_count)]
        return out

    def payload(self, cur, object_id, source):
        start = cur.offset
        size = cur.word()
        self.extent(cur.offset, (size + 3) & ~3)
        payload = self.data[cur.offset:cur.offset + size]
        out = {'record_offset': start, 'offset': cur.offset, 'size': size, 'object_id': object_id,
               'sha256': hashlib.sha256(payload).hexdigest(), 'source': source}
        cur.offset += (size + 3) & ~3
        self.objects[object_id] = out
        self.payloads.append(out)
        return out

    def register_symbols(self, t, value, path):
        self.node()
        if path in self.symbols:
            # Preserve declaration order, while lookup reports the repeated name.
            self.symbols[path].append({'typedef': t, 'value': value})
        else:
            self.symbols[path] = [{'typedef': t, 'value': value}]
        if t['elements']:
            child = dict(t, elements=0, storage_bytes=t['element_storage_bytes'])
            for i, v in enumerate(value['elements']):
                self.register_symbols(child, v, f'{path}[{i}]')
        elif t['class_id'] == 5:
            for m, v in zip(t['members'], value['members']):
                self.register_symbols(m, v, path + '.' + (m['name']['text'] or ''))

    def parse(self):
        tag, offset = Cursor(self, 0).words(2)
        if tag != 0xfeff0901:
            raise InvalidFx(f'not FX9 FEFF0901: {tag:#x}')
        cur = Cursor(self, self.relative(offset))
        metadata_offset = cur.offset
        params, techniques, shader_count, self.object_count = cur.words(4)
        self.count(params, 16, cur)
        self.count(techniques, 12, cur)
        self.count(self.object_count)
        parameters = [self.parameter(cur, f'parameter/{i}') for i in range(params)]
        tech = [self.pass_or_technique(cur, f'technique/{i}', True) for i in range(techniques)]
        for p in parameters:
            name = p['typedef']['name']['text'] or ''
            self.register_symbols(p['typedef'], p['value'], name)
            for a in p['annotations']:
                self.register_symbols(a['typedef'], a['value'], name + '@' + (a['typedef']['name']['text'] or ''))
        strings, resources = cur.words(2)
        self.count(strings, 8, cur)
        self.count(resources, 24, cur)
        for i in range(strings):
            object_id = cur.word()
            if object_id >= self.object_count:
                raise InvalidFx(f'string object id {object_id} out of range')
            self.payload(cur, object_id, f'object_record/{i}')
        for i in range(resources):
            start = cur.offset
            technique, index, element, state_index, usage = cur.words(5)
            try:
                if technique == U32_MAX:
                    v = parameters[index]['value']
                    if 'elements' in v and element != U32_MAX:
                        v = v['elements'][element]
                    state = v['states'][state_index]
                else:
                    state = tech[technique]['passes'][index]['states'][state_index]
            except (IndexError, KeyError) as exc:
                raise InvalidFx(f'invalid resource target at {start:#x}') from exc
            if usage > 2:
                raise InvalidFx(f'unknown resource usage {usage} at {start:#x}')
            # Scalar FXLC/reference state has the original zero-initialized
            # object_id=0. It is an explicit slot, never a fabricated shader.
            object_id = state['value'].get('object_id', 0)
            if object_id >= self.object_count:
                raise InvalidFx(f'resource object id {object_id} out of range')
            payload = self.payload(cur, object_id, f'resource/{i}')
            raw = self.data[payload['offset']:payload['offset'] + payload['size']]
            link = {'offset': start, 'technique_index': technique, 'index': index, 'element_index': element,
                    'state_index': state_index, 'usage': usage, 'target': state['path'], 'payload': payload}
            state['binding'] = ('shader_or_expression', 'parameter', 'array_selector')[usage]
            state.setdefault('resource_records', []).append(i)
            if usage in (1, 2):
                if usage == 2:
                    if len(raw) < 4:
                        raise InvalidFx('truncated array-selector name size')
                    name_size = struct.unpack_from('<I', raw)[0]
                    if name_size > len(raw) - 4:
                        raise InvalidFx('array-selector name extent outside object')
                    name_bytes, expression_offset = raw[4:4 + name_size], 4 + name_size
                    link['selector_expression'] = decode_bytecode(raw[expression_offset:], payload['offset'] + expression_offset)
                else:
                    name_bytes = raw
                if b'\0' not in name_bytes:
                    raise InvalidFx(f'reference has no bounded NUL at {payload["offset"]:#x}')
                name = name_bytes.split(b'\0', 1)[0].decode('latin1')
                matches = self.symbols.get(name, [])
                if not matches:
                    raise InvalidFx(f'unresolved parameter {name!r} at {start:#x}')
                link.update(parameter_name=name, matching_declarations=len(matches), resolved_symbol_key=name)
            elif raw:
                link['program'] = decode_bytecode(raw, payload['offset'])
                payload['program'] = link['program']
            self.resources.append(link)
        # Decode shader-typed initial object records as well as pass resources.
        object_declarations = {}
        for ref in self.object_refs:
            object_declarations.setdefault(ref['object_id'], []).append(ref)
        for p in self.payloads:
            refs = object_declarations.get(p['object_id'], ())
            p['declaration_lookup_object_id'] = p['object_id']
            if p['source'].startswith('object_record/') and refs and refs[-1]['type'] in (15, 16) and p['size']:
                p['program'] = decode_bytecode(self.data[p['offset']:p['offset'] + p['size']], p['offset'])
        return {'format': 'FEFF0901', 'source_schema': SOURCE, 'size': len(self.data),
                'sha256': hashlib.sha256(self.data).hexdigest(), 'metadata_offset': metadata_offset,
                'metadata_end_offset': cur.offset, 'trailing_bytes': len(self.data) - cur.offset,
                'shader_bookkeeping_count': shader_count, 'object_count': self.object_count,
                'parameters': parameters, 'techniques': tech, 'objects_ordered': self.payloads,
                'final_object_slots': self.objects, 'resources_ordered': self.resources,
                'object_declarations_ordered': object_declarations,
                'state_inventory': sorted({s['operation_name'] for s in self.states}),
                'symbol_declarations_ordered': {name: [
                    {'typedef_offset': m['typedef']['offset'], 'value_offset': m['value']['offset'],
                     'type': m['typedef']['type'], 'class_id': m['typedef']['class_id'],
                     'object_id': m['value'].get('object_id')} for m in matches]
                    for name, matches in self.symbols.items()}}


def load_bounded(path):
    if path.stat().st_size > MAX_FILE:
        raise InvalidFx(f'oversized input: {path}')
    with path.open('rb') as stream:
        data = stream.read(MAX_FILE + 1)
    if len(data) > MAX_FILE:
        raise InvalidFx(f'oversized input: {path}')
    return data


def selfcheck():
    # Tiny actual-layout empty-technique container; malformed count must fail.
    data = struct.pack('<8I', 0xfeff0901, 0, 0, 0, 0, 0, 0, 0)
    assert Effect(data).parse()['techniques'] == []
    try:
        Effect(struct.pack('<8I', 0xfeff0901, 0, 0xffffffff, 0, 0, 0, 0, 0)).parse()
    except InvalidFx:
        pass
    else:
        raise AssertionError('unbounded count accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', nargs='*', type=Path)
    parser.add_argument('--member-root', type=Path, help='engine-members root; expands shader_f1/f2/f3/fs separately')
    parser.add_argument('--manifest', type=Path, default=Path('analysis/assets/engine-extraction.json'))
    parser.add_argument('--output', type=Path)
    parser.add_argument('--shader-output', type=Path, help='private extracted programs for CPU reference; never release')
    parser.add_argument('--selfcheck', action='store_true')
    args = parser.parse_args()
    if args.selfcheck:
        selfcheck()
        return
    inputs = args.inputs
    identities = {}
    if args.member_root:
        if inputs:
            parser.error('--member-root cannot be combined with positional inputs')
        manifest = json.loads(args.manifest.read_text())
        for archive in manifest['archives']:
            identity = Path(archive['source']).stem
            if identity not in ('shader_f1', 'shader_f2', 'shader_f3', 'shader_fs'):
                continue
            for member in archive['members']:
                if not member['name'].endswith('.fxo'):
                    continue
                name = member['name']
                if Path(name).name != name:
                    raise InvalidFx('manifest member escapes archive directory')
                path = args.member_root / identity / name
                inputs.append(path)
                identities[str(path)] = {'archive_source': archive['source'], 'archive_sha256': archive['sha256'],
                    'member_sha256': member['sha256'], 'member_size': member['unpacked'],
                    'stored_offset': member['offset'], 'stored_size': member['stored']}
        if len(inputs) != 345 or len(identities) != 345:
            parser.error(f'expected 345 archive-distinct manifest FXOs, found {len(inputs)}')
    if not inputs or args.output is None:
        parser.error('inputs and --output required')
    effects = []
    for path in inputs:
        data = load_bounded(path)
        identity = identities.get(str(path))
        if identity and (len(data) != identity['member_size']
                         or hashlib.sha256(data).hexdigest() != identity['member_sha256']):
            raise InvalidFx(f'immutable manifest identity mismatch: {path}')
        try:
            effect = Effect(data).parse()
        except (ValueError, IndexError, KeyError, struct.error) as exc:
            raise InvalidFx(f'{path.parent.name}/{path.name}: {exc}') from exc
        effect.update(path=str(path), archive=path.parent.name, member=path.name, input_identity=identity)
        if args.shader_output:
            args.shader_output.mkdir(parents=True, exist_ok=True)
            for p in effect['objects_ordered']:
                program = p.get('program')
                if program and program.get('kind') in ('vertex_shader', 'pixel_shader', 'vertex', 'pixel', 'vs', 'ps'):
                    name = f'{path.parent.name}--{path.name}--{p["record_offset"]:08x}.bin'
                    (args.shader_output / name).write_bytes(data[p['offset']:p['offset'] + p['size']])
                    p['extracted_path'] = str(args.shader_output / name)
        effects.append(effect)
    observations = {'opcode_union': set(), 'preshader_opcode_union': set(), 'shader_versions': set(),
                    'constant_names': set(), 'diagnostics': []}
    def collect(value):
        if isinstance(value, dict):
            kind = value.get('kind')
            if kind in ('vs', 'ps', 'vertex_shader', 'pixel_shader'):
                observations['shader_versions'].add((kind, value['version']['major'], value['version']['minor']))
                observations['opcode_union'].update(value.get('opcode_names', ()))
            if kind in ('preshader', 'fxlc'):
                observations['preshader_opcode_union'].update(value.get('opcode_names', ()))
            if kind == 'CTAB':
                for constant in value.get('constants', ()):
                    if constant.get('name'):
                        observations['constant_names'].add(constant['name']['text'])
            if value.get('diagnostics'):
                observations['diagnostics'].extend(value['diagnostics'])
            for child in value.values():
                collect(child)
        elif isinstance(value, list):
            for child in value:
                collect(child)
    collect(effects)
    out = {'schema_version': 1, 'effects': effects, 'effect_count': len(effects),
           'state_union': sorted({s for e in effects for s in e['state_inventory']}),
           'claim': 'CPU declared graph only; not GPU technique validity, execution, or framebuffer parity'}
    out.update({key: sorted(value) if isinstance(value, set) else value for key, value in observations.items()})
    out['declared_graph_has_unsupported_records'] = bool(observations['diagnostics'])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, indent=2, allow_nan=False) + '\n')




if __name__ == '__main__':
    main()
