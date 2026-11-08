"""Private, device-free D3D9 token/constant/preshader evidence decoder.

Independent Python implementation of factual wire formats, not a Wine code port.
FXLC structural authority: supplied original42 source/machine predicates recorded in
analysis/ghidra/private-fx-evidence/privateoriginal42-preshader-validation-contract.json
and the corresponding preshader layout/math contracts; execution is separate.
Schema sources (Wine LGPL-2.1-or-later, consulted rather than copied):
https://github.com/wine-mirror/wine/tree/63f62f7cd6964f544b08ae191d6a3d08fc8e5925
  include/d3d9types.h; include/d3dx9shader.h;
  dlls/d3dx9_36/{shader,preshader,effect}.c; dlls/wined3d/shader_sm1.c
Microsoft token/layout documentation:
https://learn.microsoft.com/en-us/windows-hardware/drivers/display/instruction-token
https://learn.microsoft.com/en-us/windows-hardware/drivers/display/source-parameter-token
https://learn.microsoft.com/en-us/windows-hardware/drivers/display/destination-parameter-token
https://learn.microsoft.com/en-us/windows-hardware/drivers/display/shader-relative-addressing
https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3d9types/ne-d3d9types-_d3dshader_instruction_opcode_type

No execution, assembly translation, device calls, or guessed record scanning.
Offsets are absolute byte offsets; integers retain original unsigned token bits.
Nonfinite literal values use float.hex() strings, making results strict-JSON safe.
Unsupported records retain raw tokens and explicit diagnostics. Bounds errors
raise ValueError rather than returning a misleading partial successful decode.
"""

import struct

WINE_REVISION = "63f62f7cd6964f544b08ae191d6a3d08fc8e5925"
MAX_BYTES = 16 * 1024 * 1024
MAX_RECORDS = 262144
MAX_DEPTH = 32

OPCODES = dict(enumerate("nop mov add sub mad mul rcp rsq dp3 dp4 min max slt sge exp log lit dst lrp frc m4x4 m4x3 m3x4 m3x3 m3x2 call callnz loop ret endloop label dcl pow crs sgn abs nrm sincos rep endrep if ifc else endif break breakc mova defb defi".split()))
OPCODES.update(dict(enumerate("texcoord texkill tex texbem texbeml texreg2ar texreg2gb texm3x2pad texm3x2tex texm3x3pad texm3x3tex texm3x3diff texm3x3spec texm3x3vspec expp logp cnd def texreg2rgb texdp3tex texm3x2depth texdp3 texm3x3 texdepth cmp bem dp2add dsx dsy texldd setp texldl breakp".split(), 64)))
OPCODES.update({0xfffd: "phase", 0xfffe: "comment", 0xffff: "end"})
REGISTERS = "temp input const addr_or_texture rastout attrout output constint colorout depthout sampler const2 const3 const4 constbool loop tempfloat16 misctype label predicate".split()
SOURCE_MODIFIERS = "none neg bias biasneg sign signneg comp x2 x2neg dz dw abs absneg not".split()
CLASSES = "scalar vector matrix_rows matrix_columns object struct".split()
TYPES = "void bool int float string texture texture1d texture2d texture3d texturecube sampler sampler1d sampler2d sampler3d samplercube pixelshader vertexshader pixelfragment vertexfragment unsupported".split()
REGISTER_SETS = "bool int4 float4 sampler".split()
USAGES = "position blendweight blendindices normal psize texcoord tangent binormal tessfactor positiont color fog depth sample".split()
PRES_OPS = {0x000: ("nop", 0), 0x100: ("mov", 1), 0x101: ("neg", 1), 0x103: ("rcp", 1), 0x104: ("frc", 1), 0x105: ("exp", 1), 0x106: ("log", 1), 0x107: ("rsq", 1), 0x108: ("sin", 1), 0x109: ("cos", 1), 0x10a: ("asin", 1), 0x10b: ("acos", 1), 0x10c: ("atan", 1), 0x200: ("min", 2), 0x201: ("max", 2), 0x202: ("lt", 2), 0x203: ("ge", 2), 0x204: ("add", 2), 0x205: ("mul", 2), 0x206: ("atan2", 2), 0x208: ("div", 2), 0x300: ("cmp", 3), 0x500: ("dot", 2)}
FOURCC = {0x42415443: "CTAB", 0x53455250: "PRES", 0x54494c43: "CLIT", 0x434c5846: "FXLC", 0x49535250: "PRSI"}


def _name(names, value):
    return names[value] if 0 <= value < len(names) else f"unknown_{value}"


class _Reader:
    def __init__(self, payload, base):
        if not isinstance(payload, bytes):
            raise TypeError("payload must be bytes")
        if len(payload) > MAX_BYTES or base < 0:
            raise ValueError("payload size/absolute offset exceeds decoder contract")
        self.data, self.base = payload, base
        self.remaining_nodes = MAX_RECORDS

    def check(self, offset, size):
        if offset < 0 or size < 0 or offset > len(self.data) - size:
            raise ValueError(f"bytecode extent out of bounds at {self.base + offset:#x}, size {size}")

    def count(self, offset, count, stride):
        if count > MAX_RECORDS:
            raise ValueError(f"record count exceeds bound at {self.base + offset:#x}")
        self.check(offset, count * stride)

    def unpack(self, fmt, offset):
        self.check(offset, struct.calcsize(fmt))
        return struct.unpack_from(fmt, self.data, offset)

    def word(self, offset):
        return self.unpack("<I", offset)[0]

    def tokens(self, offset, count):
        self.count(offset, count, 4)
        return list(self.unpack(f"<{count}I", offset)) if count else []

    def string(self, offset):
        if offset == 0:
            return None
        self.check(offset, 1)
        end = self.data.find(b"\0", offset)
        if end < 0:
            raise ValueError(f"unterminated CTAB string at {self.base + offset:#x}")
        return {"offset": self.base + offset, "text": self.data[offset:end].decode("latin1"), "raw_hex": self.data[offset:end].hex()}

    def node(self, depth):
        self.remaining_nodes -= 1
        if depth > MAX_DEPTH or self.remaining_nodes < 0:
            raise ValueError("nested bytecode/type record budget exceeded")


def _diagnostic(kind, offset, message, raw_tokens=None):
    value = {"kind": kind, "offset": offset, "message": message}
    if raw_tokens is not None:
        value["raw_tokens"] = raw_tokens
    return value


def _ctab(data, base):
    r = _Reader(data, base)
    size, creator, version, count, info, flags, target = r.unpack("<7I", 0)
    if size != 28:
        raise ValueError(f"invalid CTAB header size {size} at {base:#x}")
    r.count(info, count, 20)
    diagnostics = []
    active = set()

    def type_tree(offset, depth=0):
        r.node(depth)
        if offset in active:
            raise ValueError(f"cyclic CTAB type at {base + offset:#x}")
        active.add(offset)
        cls, typ, rows, columns, elements, members, member_info = r.unpack("<6HI", offset)
        r.count(member_info, members, 8)
        result = {"offset": base + offset, "raw_hex": data[offset:offset + 16].hex(), "class": cls, "class_name": _name(CLASSES, cls), "type": typ, "type_name": _name(TYPES, typ), "rows": rows, "columns": columns, "elements": elements, "struct_member_count": members, "struct_member_info_offset": base + member_info if member_info else None, "members": []}
        if cls >= len(CLASSES) or typ >= len(TYPES):
            diagnostics.append(_diagnostic("unsupported_ctab_type", base + offset, "Unknown CTAB class/type; exact record retained."))
        for i in range(members):
            member_offset = member_info + i * 8
            name, child = r.unpack("<2I", member_offset)
            result["members"].append({"offset": base + member_offset, "name": r.string(name), "type": type_tree(child, depth + 1)})
        active.remove(offset)
        return result

    def layout(tree, regset, depth=0):
        r.node(depth)
        cls, rows, cols = tree["class"], tree["rows"], tree["columns"]
        members = []
        registers = words = 0
        if cls == 5:
            for child in tree["members"]:
                item = layout(child["type"], regset, depth + 1)
                members.append({"name": child["name"], "register_offset": registers, "default_word_offset": words, "layout": item})
                registers += item["register_span"]
                words += item["default_word_span"]
        elif regset == 0 and cls in (0, 1, 2, 3):
            registers = words = rows * cols
        elif regset in (1, 2) and cls in (0, 1, 2, 3):
            registers = (1 if cls == 1 else rows * cols) if cls < 2 else (rows if cls == 2 else cols)
            words = (cols if cls == 3 else rows) * 4
        elif regset == 3 and cls == 4:
            registers, words = 1, rows * cols
        else:
            diagnostics.append(_diagnostic("unsupported_ctab_mapping", tree["offset"], f"Cannot map class {cls} to register set {regset}; no mapping inferred."))
        # Arrays are represented by exact stride/count, not potentially enormous expansion.
        n = max(1, tree["elements"])
        return {"element_count": tree["elements"], "element_register_stride": registers, "element_default_word_stride": words, "register_span": registers * n, "default_word_span": words * n, "members": members}

    constants = []
    for i in range(count):
        offset = info + i * 20
        name, regset, index, regcount, reserved, typ, default = r.unpack("<I4H2I", offset)
        tree = type_tree(typ)
        mapping = layout(tree, regset)
        default_words = mapping["default_word_span"]
        if default:
            r.count(default, default_words, 4)
        constants.append({"offset": base + offset, "raw_hex": data[offset:offset + 20].hex(), "name": r.string(name), "register_set": regset, "register_set_name": _name(REGISTER_SETS, regset), "register_index": index, "register_count": regcount, "reserved": reserved, "type": tree, "mapping": {"register_start": index, "register_end": index + regcount, "declared_register_count": regcount, "layout": mapping}, "default_value_offset": base + default if default else None, "default_value_raw_words": r.tokens(default, default_words) if default else None})
    return {"kind": "CTAB", "offset": base, "size": size, "creator": r.string(creator), "version": version, "constant_count": count, "constant_info_offset": base + info, "flags": flags, "target": r.string(target), "constants": constants, "diagnostics": diagnostics}


def _pres_register(r, offset):
    table, raw_offset = r.unpack("<2I", offset)
    return {"offset": r.base + offset, "table": table, "encoded_component_offset": raw_offset}


def _fxlc(data, base):
    r = _Reader(data, base)
    count = r.word(0)
    # Original42 validates structure, not opcode, arity, or component profiles.
    # Each instruction has two header words and at least one three-word output.
    r.count(4, count, 20)
    r.remaining_nodes -= count
    offset = 4
    instructions, diagnostics = [], []

    def operand(destination=False):
        nonlocal offset
        start = offset
        relative_count = r.word(offset)
        if destination and relative_count:
            raise ValueError(f"FXLC destination relative count must be zero at {base + start:#x}")
        r.count(offset + 4, relative_count + 1, 8)
        if relative_count > r.remaining_nodes:
            raise ValueError("FXLC record budget exceeded")
        r.remaining_nodes -= relative_count
        offset += 4
        relatives = []
        for _ in range(relative_count):
            reg = _pres_register(r, offset)
            if reg["table"] == 9:
                raise ValueError(f"FXLC relative register table 9 is invalid at {base + offset:#x}")
            if not 1 <= reg["table"] <= 7:
                diagnostics.append(_diagnostic("unsupported_preshader_table", base + offset, "FXLC register table has no proven execution addressing", r.tokens(offset, 2)))
            relatives.append(reg)
            offset += 8
        reg = _pres_register(r, offset)
        if destination:
            if not 4 <= reg["table"] <= 7:
                raise ValueError(f"FXLC destination register table is invalid at {base + offset:#x}")
        elif not 1 <= reg["table"] <= 9:
            raise ValueError(f"FXLC source register table is invalid at {base + offset:#x}")
        if reg["table"] == 8:
            diagnostics.append(_diagnostic("unsupported_preshader_table", base + offset, "FXLC register table has no proven execution addressing", r.tokens(offset, 2)))
        offset += 8
        return {"offset": base + start, "raw_tokens": r.tokens(start, (offset - start) // 4), "relative_count": relative_count, "relative_registers": relatives, "register": reg}

    for _ in range(count):
        start = offset
        token, inputs = r.unpack("<2I", offset)
        offset += 8
        r.count(offset, inputs + 1, 12)
        if inputs + 1 > r.remaining_nodes:
            raise ValueError("FXLC record budget exceeded")
        r.remaining_nodes -= inputs + 1
        opcode, components = (token >> 20) & 0x7ff, token & 0xfffff
        known = PRES_OPS.get(opcode)
        if opcode == 0x70e and inputs in (6, 8):
            known = ("d3ds_dotswiz", inputs)
        name = known[0] if known else "unknown"
        args = [operand() for _ in range(inputs)]
        out = operand(destination=True)
        raw = r.tokens(start, (offset - start) // 4)
        if known is None:
            diagnostics.append(_diagnostic("unsupported_preshader_instruction", base + start, "FXLC opcode has no known execution semantics", raw))
        elif inputs != known[1]:
            diagnostics.append(_diagnostic("unsupported_preshader_instruction", base + start, "FXLC declared input count differs from known opcode profile", raw))
        instructions.append({"offset": base + start, "end_offset": base + offset, "token": token, "raw_tokens": raw, "opcode": opcode, "opcode_name": name, "component_count": components, "scalar_first_input": bool(token & 0x80000000), "input_count": inputs, "inputs": args, "output": out, "all_components_reduction": opcode == 0x500, "dotswiz_dimension": inputs // 2 if opcode == 0x70e and inputs in (6, 8) else None})
    # Both original42 and Wine consume exactly the declared instruction count.
    # Retain the remaining words without assigning sentinel/footer semantics.
    tail = {"offset": base + offset, "end_offset": base + len(data), "raw_tokens": r.tokens(offset, (len(data) - offset) // 4), "execution_status": "outside_declared_instruction_count", "semantic_status": "unassigned"}
    return {"kind": "FXLC", "offset": base, "instruction_count": count, "instructions": instructions, "end_offset": base + offset, "unexecuted_tail": tail, "opcodes": [x["opcode"] for x in instructions], "opcode_names": [x["opcode_name"] for x in instructions], "diagnostics": diagnostics}


def _clit(data, base):
    r = _Reader(data, base)
    count = r.word(0)
    r.count(4, count, 8)
    constants = []
    for i in range(count):
        offset = 4 + i * 8
        lo, hi = r.unpack("<2I", offset)
        value = r.unpack("<d", offset)[0]
        constants.append({"offset": base + offset, "raw_words": [lo, hi], "bits": f"0x{hi:08x}{lo:08x}", "binary64_hex": value.hex()})
    end = 4 + count * 8
    diagnostics = []
    if end < len(data):
        diagnostics.append(_diagnostic("trailing_clit_tokens", base + end, "Words beyond declared CLIT doubles retained.", r.tokens(end, (len(data) - end) // 4)))
    return {"kind": "CLIT", "offset": base, "constant_count": count, "constants": constants, "end_offset": base + end, "diagnostics": diagnostics}


def _prsi(data, base):
    # Independent factual schema from supplied original42 construction/application:
    # privateoriginal42-preshader-layout-contract.json, machine100e8920..8945
    # and100fa6d4..100fa7df. Six header DWORDs precede three count-first maps.
    r = _Reader(data, base)
    if len(data) % 4:
        raise ValueError(f"PRSI must contain whole DWORD tokens at {base:#x}")
    header = r.tokens(0, 6)
    offset = 24
    maps = []
    for family, first, span in zip(("float4", "bool", "int4"), header[:3], header[3:6]):
        count_offset = offset
        count = r.word(offset)
        offset += 4
        r.count(offset, count, 8)
        pairs = []
        for i in range(count):
            pair_offset = offset + i * 8
            start, length = r.unpack("<2I", pair_offset)
            components = 1 if family == "bool" else 4
            pairs.append({"offset": base + pair_offset, "raw_tokens": [start, length], "register_start": start, "register_count": length, "source_double_start": start * 4, "source_double_count": length * components, "source_double_stride": 4 if family == "bool" else 1, "destination_word_start": start * components, "destination_word_count": length * components})
        offset += count * 8
        # First header term contributes capacity; second also gates output copies.
        # No unsupported author-level input-prefix/output-start name is inferred.
        maps.append({"register_set_name": family, "raw_window_tokens": [first, span], "output_enabled": span != 0, "count_offset": base + count_offset, "range_count": count, "output_ranges": pairs, "end_offset": base + offset})
    tail = r.tokens(offset, (len(data) - offset) // 4)
    diagnostics = []
    if tail:
        diagnostics.append(_diagnostic("unsupported_prsi_tail", base + offset, "Unassigned PRSI words after all three count-first maps retained.", tail))
    return {"kind": "PRSI", "offset": base, "raw_header_tokens": header, "output_maps": maps, "end_offset": base + offset, "unassigned_tail_tokens": tail, "structure_complete": True, "mapping_complete": not tail, "diagnostics": diagnostics}


def _register(token, offset, role, kind, major):
    typ = ((token >> 28) & 7) | ((token >> 8) & 0x18)
    index = token & 0x7ff
    name = _name(REGISTERS, typ)
    if typ == 3:
        name = "addr" if kind == "vs" else "texture"
    if typ == 6:
        name = "output" if major >= 3 else "texcoord_output"
    result = {"offset": offset, "token": token, "role": role, "register_type": typ, "register_type_name": name, "register_index": index, "relative": bool(token & 0x2000), "parameter_bit": bool(token & 0x80000000)}
    if typ in (11, 12, 13):
        result["constant_index"] = index + (typ - 10) * 2048
    elif typ == 2:
        result["constant_index"] = index
    if typ == 4:
        result["register_semantic"] = _name(["position", "fog", "point_size"], index)
    if typ == 17:
        result["register_semantic"] = _name(["position", "face"], index)
    if role == "destination":
        mask, mod, shift = (token >> 16) & 15, (token >> 20) & 15, (token >> 24) & 15
        result.update(write_mask=mask, write_components="".join(c for i, c in enumerate("xyzw") if mask & (1 << i)), destination_modifier=mod, destination_modifiers=[n for bit, n in ((1, "saturate"), (2, "partial_precision"), (4, "centroid")) if mod & bit], destination_shift_bits=shift, destination_shift_signed=shift if shift < 8 else shift - 16)
    else:
        swizzle = (token >> 16) & 255
        modifier = (token >> 24) & 15
        result.update(swizzle_bits=swizzle, swizzle="".join("xyzw"[(swizzle >> (2 * i)) & 3] for i in range(4)), source_modifier=modifier, source_modifier_name=_name(SOURCE_MODIFIERS, modifier))
    return result


def _roles(opcode, kind, major, minor):
    if opcode == 31:
        return ["declaration", "destination"]
    if opcode in (47, 48, 81):
        return ["destination"] + ["bool_literal" if opcode == 47 else "int_literal" if opcode == 48 else "float_literal"] * (1 if opcode == 47 else 4)
    if opcode in (0, 28, 29, 39, 42, 43, 44, 0xfffd):
        return []
    if opcode in (25, 30, 38, 40, 96):
        return ["source"]
    if opcode in (26, 27, 41, 45):
        return ["source", "source"]
    if opcode in (64, 66):
        n = (0 if minor < 4 else 1) if major == 1 else (2 if opcode == 66 else 1)
        return ["destination"] + ["source"] * n
    if opcode in (65, 87):
        return ["destination"]
    if opcode in (34, 37):
        return ["destination"] + ["source"] * (1 if major >= 3 else 3)
    if opcode == 93:
        return ["destination"] + ["source"] * 4
    if opcode in (4, 18, 80, 88, 90):
        return ["destination"] + ["source"] * 3
    if opcode in (2, 3, 5, 8, 9, 10, 11, 12, 13, 17, 20, 21, 22, 23, 24, 32, 33, 76, 89, 94, 95):
        return ["destination", "source", "source"]
    if opcode in (1, 6, 7, 14, 15, 16, 19, 35, 36, 46, 67, 68, 69, 70, 71, 72, 73, 74, 75, 77, 78, 79, 82, 83, 84, 85, 86, 91, 92):
        return ["destination", "source"]
    return None


def _decode(payload, absolute_offset, depth):
    r = _Reader(payload, absolute_offset)
    r.node(depth)
    if len(payload) < 4 or len(payload) % 4:
        raise ValueError("bytecode must contain whole DWORD tokens")
    token = r.word(0)
    signature, major, minor = token >> 16, (token >> 8) & 255, token & 255
    kind = "vs" if signature == 0xfffe else "ps" if signature == 0xffff else "fxlc" if signature == 0x4658 else "preshader" if token == 0x54580100 else None
    if kind is None:
        raise ValueError(f"unsupported bytecode signature {token:#010x} at {absolute_offset:#x}")
    if kind == "fxlc" and token not in (0x46580200, 0x46580201):
        raise ValueError(f"unsupported FXLC version token {token:#010x} at {absolute_offset:#x}")
    if kind in ("vs", "ps") and major not in (1, 2, 3):
        raise ValueError(f"unsupported shader version {major}.{minor}")
    shader = kind in ("vs", "ps")
    result = {"kind": kind, "offset": absolute_offset, "byte_size": len(payload), "version": {"token": token, "major": major, "minor": minor}, "instructions": [], "comments": [], "end_offset": None, "diagnostics": [], "opcodes": [], "opcode_names": []}
    offset = 4
    ended = False
    while offset < len(payload):
        r.node(depth)
        start = offset
        instruction = r.word(offset)
        opcode = instruction & 0xffff
        offset += 4
        if instruction == 0xffff:
            result["end_token_offset"] = absolute_offset + start
            result["end_offset"] = absolute_offset + offset
            ended = True
            break
        if opcode == 0xfffe:
            words = (instruction >> 16) & 0x7fff
            r.count(offset, words, 4)
            raw = r.tokens(offset, words)
            fourcc = raw[0] if raw else None
            section_name = FOURCC.get(fourcc, "unknown")
            comment = {"kind": section_name, "offset": absolute_offset + start, "token": instruction, "word_count": words, "fourcc": fourcc, "payload_offset": absolute_offset + offset, "end_offset": absolute_offset + offset + words * 4, "raw_tokens": raw}
            section = payload[offset + 4:offset + words * 4] if words else b""
            base = absolute_offset + offset + 4
            if section_name == "CTAB":
                comment["decoded"] = _ctab(section, base)
            elif section_name == "CLIT":
                comment["decoded"] = _clit(section, base)
            elif section_name == "FXLC":
                comment["decoded"] = _fxlc(section, base)
            elif section_name == "PRES":
                if words == 1:
                    # An authored FourCC-only PRES is a real empty declaration,
                    # not a version token or program. Wine preshader.c:391-411
                    # returns count=1, then :1144-1148 accepts missing FXLC.
                    # Do not imitate its out-of-section initial magic read.
                    comment["empty_declaration"] = True
                    comment["data_offset"] = base
                    comment["data_byte_size"] = 0
                else:
                    try:
                        comment["decoded"] = _decode(section, base, depth + 1)
                    except ValueError as exc:
                        raise ValueError(f"PRES comment at {absolute_offset + start:#x}, token {instruction:#010x}, declared words {words}, data offset {base:#x}, data bytes {len(section)}, leading tokens {raw[:4]}: {exc}") from exc
                    comment["decoded"]["kind"] = "preshader"
            elif section_name == "PRSI":
                comment["decoded"] = _prsi(section, base)
            else:
                comment["diagnostics"] = [_diagnostic("unsupported_comment", absolute_offset + start, "Unknown comment preserved without interpreting its payload.", raw)]
            result["comments"].append(comment)
            offset += words * 4
            continue
        if not shader:
            # A preshader is a version followed by bounded COMMENT sections,
            # not a GPU instruction stream. No scanning for the next FourCC.
            raw = r.tokens(start, (len(payload) - start) // 4)
            result["diagnostics"].append(_diagnostic("unsupported_preshader_record", absolute_offset + start, "Non-comment record has no primary-source extent schema; remaining words retained.", raw))
            offset = len(payload)
            break
        roles = _roles(opcode, kind, major, minor)
        if major >= 2:
            size = (instruction >> 24) & 15
        elif roles is not None:
            size = len(roles)
        else:
            raw = r.tokens(start, (len(payload) - start) // 4)
            result["instructions"].append({"offset": absolute_offset + start, "opcode": opcode, "opcode_name": f"unknown_{opcode:04x}", "token": instruction, "raw_tokens": raw, "operands": [], "unsupported_extent": True})
            result["diagnostics"].append(_diagnostic("unsupported_sm1_extent", absolute_offset + start, "Unknown SM1 opcode has no length field; remaining stream retained, not scanned.", raw))
            result["end_offset"] = absolute_offset + start
            offset = len(payload)
            break
        r.count(offset, size, 4)
        end = offset + size * 4
        record = {"offset": absolute_offset + start, "end_offset": absolute_offset + end, "token": instruction, "opcode": opcode, "opcode_name": OPCODES.get(opcode, f"unknown_{opcode:04x}"), "operand_word_count": size, "raw_tokens": [instruction] + r.tokens(offset, size), "control_bits": (instruction >> 16) & 255, "predicated": bool(instruction & 0x10000000), "coissue": bool(instruction & 0x40000000), "operands": []}
        if opcode in (41, 45, 94):
            record["comparison"] = _name(["reserved", "gt", "eq", "ge", "lt", "ne", "le"], record["control_bits"])
        if opcode == 66:
            record["texture_controls"] = [n for bit, n in ((1, "project"), (2, "bias")) if record["control_bits"] & bit]
        if roles is None:
            result["diagnostics"].append(_diagnostic("unsupported_opcode", absolute_offset + start, "Unknown instruction layout; explicit SM2+ extent retained.", record["raw_tokens"]))
            offset = end
        else:
            # Actual token order: destination, predicate, ordinary sources.
            # Pinned shader_sm1.c:773-785 disambiguates Microsoft's wording.
            if record["predicated"]:
                roles = roles.copy()
                roles.insert(1 if roles and roles[0] == "destination" else 0, "predicate")
            for role in roles:
                if offset + 4 > end:
                    raise ValueError(f"instruction operands exceed encoded extent at {absolute_offset + start:#x}")
                value = r.word(offset)
                absolute = absolute_offset + offset
                offset += 4
                if role == "declaration":
                    usage = value & 15
                    typ = (value >> 27) & 15
                    operand = {"role": role, "offset": absolute, "token": value, "usage": usage, "usage_name": _name(USAGES, usage), "usage_index": (value >> 16) & 15, "texture_type": typ, "texture_type_name": _name(["unknown", "1d", "2d", "cube", "volume"], typ)}
                elif role.endswith("literal"):
                    literal = bool(value) if role == "bool_literal" else struct.unpack("<i", struct.pack("<I", value))[0] if role == "int_literal" else struct.unpack("<f", struct.pack("<I", value))[0].hex()
                    operand = {"role": role, "offset": absolute, "token": value, "bits": f"0x{value:08x}", "value": literal}
                else:
                    operand = _register(value, absolute, role, kind, major)
                    if operand["register_type"] >= len(REGISTERS) or (role != "destination" and operand["source_modifier"] >= len(SOURCE_MODIFIERS)) or (role == "destination" and operand["destination_modifier"] & 8):
                        result["diagnostics"].append(_diagnostic("unsupported_register_semantics", absolute, "Unknown register type/modifier bits retained.", [value]))
                    if not operand["parameter_bit"]:
                        raise ValueError(f"register operand missing parameter bit at {absolute:#x}")
                    if operand["relative"]:
                        if (kind == "vs" and major >= 2) or (kind == "ps" and major >= 3):
                            if offset + 4 > end:
                                raise ValueError(f"relative operand exceeds instruction at {absolute:#x}")
                            rel = r.word(offset)
                            operand["relative_token"] = _register(rel, absolute_offset + offset, "relative", kind, major)
                            if operand["relative_token"]["register_type"] not in (3, 15):
                                result["diagnostics"].append(_diagnostic("unsupported_relative_register", absolute_offset + offset, "Relative register type is not addr/loop; exact token retained.", [rel]))
                            if not rel & 0x80000000:
                                raise ValueError(f"relative operand missing parameter bit at {absolute_offset + offset:#x}")
                            offset += 4
                        elif kind == "vs" and major == 1 and role != "destination":
                            operand["implicit_relative_register"] = {"register_type": 3, "register_type_name": "addr", "register_index": 0, "component": "x"}
                        else:
                            result["diagnostics"].append(_diagnostic("unsupported_relative_mode", absolute, "Relative flag not defined for this shader version/operand role.", [value]))
                record["operands"].append(operand)
            if offset < end:
                raw = r.tokens(offset, (end - offset) // 4)
                record["unparsed_operand_tokens"] = raw
                result["diagnostics"].append(_diagnostic("unsupported_operand_tail", absolute_offset + offset, "Encoded instruction extent exceeds known operand layout; tail retained.", raw))
                offset = end
        result["instructions"].append(record)
    if shader and not ended and not any(x["kind"] == "unsupported_sm1_extent" for x in result["diagnostics"]):
        raise ValueError(f"shader END token absent within payload at {absolute_offset:#x}")
    if result["end_offset"] is None:
        result["end_offset"] = absolute_offset + offset
    if ended and offset < len(payload):
        result["diagnostics"].append(_diagnostic("trailing_bytecode_tokens", absolute_offset + offset, "Tokens after END retained; not parsed as another stream.", r.tokens(offset, (len(payload) - offset) // 4)))
    result["opcodes"] = [x["opcode"] for x in result["instructions"]]
    result["opcode_names"] = [x["opcode_name"] for x in result["instructions"]]
    if not shader:
        sections = [c for c in result["comments"] if c["kind"] in ("CTAB", "CLIT", "FXLC", "PRSI")]
        programs = [c["decoded"] for c in sections if c["kind"] == "FXLC"]
        result["instructions"] = [ins for program in programs for ins in program["instructions"]]
        result["opcodes"] = [x["opcode"] for x in result["instructions"]]
        result["opcode_names"] = [x["opcode_name"] for x in result["instructions"]]
        bindings = []
        for comment in sections:
            if comment["kind"] != "CTAB":
                continue
            for constant in comment["decoded"]["constants"]:
                table = {0: "output_bool", 1: "output_int", 2: "const"}.get(constant["register_set"])
                bindings.append({"constant_offset": constant["offset"], "name": constant["name"], "table_name": table, "register_start": constant["register_index"], "register_count": constant["register_count"], "components_per_register": 1 if table == "output_bool" else 4, "reserved": constant["reserved"]})
        unsupported = bool(result["diagnostics"]) or any(c.get("diagnostics") or c.get("decoded", {}).get("diagnostics") for c in result["comments"])
        result["graph"] = {"sections": [{"kind": c["kind"], "offset": c["offset"]} for c in sections], "constant_tables": [c["decoded"] for c in sections if c["kind"] == "CTAB"], "literal_tables": [c["decoded"] for c in sections if c["kind"] == "CLIT"], "programs": programs, "prsi_records": [c for c in sections if c["kind"] == "PRSI"], "ctab_register_set_to_table": {"bool": "output_bool", "int4": "output_int", "float4": "const", "sampler": None}, "mapping_complete": not any(c["kind"] == "PRSI" for c in sections)}
        result["graph"]["bindings"] = bindings
        result["graph"]["mapping_complete"] = not unsupported
    return result


def decode_bytecode(payload: bytes, absolute_offset: int = 0) -> dict:
    """Decode exactly one bounded shader/expression payload; never execute it."""
    return _decode(payload, absolute_offset, 0)


def selfcheck() -> None:
    """Small synthetic check; deliberately never run by corpus extraction."""
    pack = lambda *words: struct.pack(f"<{len(words)}I", *words)
    result = decode_bytecode(pack(0xfffe0200, 0x03000001, 0x800f0000, 0xa0e42001, 0xb0000000, 0xffff), 100)
    src = result["instructions"][0]["operands"][1]
    assert result["kind"] == "vs" and result["opcodes"] == [1]
    assert src["swizzle"] == "xyzw" and src["relative_token"]["offset"] == 116
    assert result["end_offset"] == 124
    expression = pack(0x46580200, 0x000afffe, 0x434c5846, 1, 0x10000001, 1, 0, 1, 0, 0, 4, 0)
    pres = decode_bytecode(expression)
    assert pres["instructions"][0]["inputs"][0]["register"]["table"] == 1
    assert pres["instructions"][0]["output"]["register"]["table"] == 4
    assert pres["graph"]["mapping_complete"]

    def fxlc(token, sources, output=(0, 4, 0), tail=()):
        return pack(1, token, len(sources), *(word for source in sources for word in source), *output, *tail)

    chain_data = fxlc(0x204fffff, [(2, 5, 3, 7, 0xffffffff, 5, 0xffffffff), (1, 2, 17, 9, 0xffffffff)], (0, 5, 3), (0xfeedface,))
    chain = _fxlc(chain_data, 100)
    ins = chain["instructions"][0]
    assert ins["component_count"] == 0xfffff and not chain["diagnostics"]
    assert ins["output"]["register"] == {"offset": 164, "table": 5, "encoded_component_offset": 3}
    assert ins["inputs"][0]["relative_count"] == 2
    assert ins["inputs"][0]["relative_registers"] == [{"offset": 116, "table": 5, "encoded_component_offset": 3}, {"offset": 124, "table": 7, "encoded_component_offset": 0xffffffff}]
    assert ins["inputs"][1]["relative_registers"] == [{"offset": 144, "table": 2, "encoded_component_offset": 17}]
    assert set(ins["inputs"][0]) == {"offset", "raw_tokens", "relative_count", "relative_registers", "register"}
    assert ins["raw_tokens"] == list(struct.unpack(f"<{(len(chain_data) - 8) // 4}I", chain_data[4:-4]))
    assert chain["unexecuted_tail"]["raw_tokens"] == [0xfeedface]
    assert chain["unexecuted_tail"]["offset"] == 172
    direct = (0, 1, 0xffffffff)
    for n in (0, 5, 0x10000, 0xfffff):
        dot = _fxlc(fxlc(0x50000000 | n, [direct, direct]), 0)
        assert dot["instructions"][0]["component_count"] == n and not dot["diagnostics"]
    for table_id in range(1, 10):
        source = _fxlc(fxlc(0x10000001, [(0, table_id, 3)]), 0)
        assert source["instructions"][0]["inputs"][0]["register"]["encoded_component_offset"] == 3
        assert bool(source["diagnostics"]) == (table_id == 8)
    for table_id in range(4, 8):
        assert not _fxlc(fxlc(0x10000001, [direct], (0, table_id, 3)), 0)["diagnostics"]
    unproven = _fxlc(fxlc(0x10000001, [(3, 0, 7, 8, 9, 0xffffffff, 11, 8, 13)]), 100)
    assert [d["offset"] for d in unproven["diagnostics"]] == [116, 124, 132, 140]
    assert [d["raw_tokens"] for d in unproven["diagnostics"]] == [[0, 7], [8, 9], [0xffffffff, 11], [8, 13]]
    assert all(d["message"] == "FXLC register table has no proven execution addressing" for d in unproven["diagnostics"])
    arity = _fxlc(fxlc(0x10000001, []), 0)
    assert arity["instructions"][0]["opcode_name"] == "mov"
    assert arity["diagnostics"][0]["message"] == "FXLC declared input count differs from known opcode profile"
    assert arity["diagnostics"][0]["raw_tokens"] == arity["instructions"][0]["raw_tokens"]
    for opcode, inputs in ((0x7fe, 1), (0x70e, 2), (0x70e, 6), (0x70e, 8)):
        data = fxlc(opcode << 20 | 5, [direct] * inputs)
        program = _fxlc(data, 0)
        named = opcode == 0x70e and inputs in (6, 8)
        assert program["instructions"][0]["opcode_name"] == ("d3ds_dotswiz" if named else "unknown")
        assert bool(program["diagnostics"]) != named
        if not named:
            assert program["diagnostics"][0]["message"] == "FXLC opcode has no known execution semantics"
            assert program["diagnostics"][0]["raw_tokens"] == program["instructions"][0]["raw_tokens"]
        wrapped = decode_bytecode(pack(0x46580200, ((len(data) // 4 + 1) << 16) | 0xfffe, 0x434c5846) + data)
        assert wrapped["graph"]["mapping_complete"] == named
    assert _fxlc(pack(0, 0xfeedface), 0)["unexecuted_tail"]["raw_tokens"] == [0xfeedface]
    mixed = _fxlc(fxlc(0x7fe00005, [(1, 8, 3, 8, 7)]), 100)
    assert [d["offset"] for d in mixed["diagnostics"]] == [116, 124, 104]
    assert [d["raw_tokens"] for d in mixed["diagnostics"][:2]] == [[8, 3], [8, 7]]
    assert mixed["diagnostics"][-1]["raw_tokens"] == mixed["instructions"][0]["raw_tokens"]
    for version in (0x46580200, 0x46580201, 0x54580100):
        assert decode_bytecode(pack(version, 0x0002fffe, 0x434c5846, 0))["version"]["token"] == version
    for version in (0x46580000, 0x46580100, 0x46580202, 0x46580300, 0x4658ffff):
        try:
            decode_bytecode(pack(version, 0x0002fffe, 0x434c5846, 0))
        except ValueError:
            pass
        else:
            raise AssertionError("unsupported expression version accepted")
    malformed = [
        pack(0xffffffff),
        pack(1, 0x10000001, 0xffffffff, 0, 4, 0),
        pack(1, 0x10000001, 1, 0xffffffff, 1, 0, 0, 4, 0),
        fxlc(0x10000001, [(1, 9, 0, 1, 0)]),
        fxlc(0x10000001, [(0, 0, 0)]),
        fxlc(0x10000001, [(0, 10, 0)]),
        fxlc(0x10000001, [direct], (1, 7, 0, 4, 0)),
        *(fxlc(0x10000001, [direct], (0, table_id, 0)) for table_id in (0, 1, 2, 3, 8, 9, 0xffffffff)),
        pack(1, 0x10000001, 1, MAX_RECORDS - 2) + pack(7, 0) * (MAX_RECORDS - 1) + pack(0, 4, 0),
        *(chain_data[:end] for end in range(4, len(chain_data) - 4, 4)),
    ]
    for data in malformed:
        try:
            _fxlc(data, 0)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid FXLC structure or budget accepted")
    legacy = decode_bytecode(pack(0xffff0104, 66, 0xb00f0000, 0xb0e40001, 0xffff))
    assert len(legacy["instructions"][0]["operands"]) == 2
    empty_pres = decode_bytecode(pack(0xfffe0101, 0x0001fffe, 0x53455250, 81, 0xa00f0000, 0, 0, 0, 0, 0xffff))
    assert empty_pres["comments"][0]["empty_declaration"] and "decoded" not in empty_pres["comments"][0]
    assert empty_pres["opcodes"] == [81] and empty_pres["instructions"][0]["offset"] == 12
    table = pack(28, 0, 0xfffe0200, 1, 28, 0, 0) + struct.pack("<I4H2I", 64, 2, 4, 1, 0, 48, 0) + struct.pack("<6HI", 1, 3, 1, 4, 1, 0, 0) + b"c\0\0\0"
    constant = decode_bytecode(pack(0xfffe0200, 0x0012fffe, 0x42415443) + table + pack(0xffff))["comments"][0]["decoded"]["constants"][0]
    assert constant["name"]["text"] == "c" and constant["mapping"]["register_start"] == 4
    assert constant["mapping"]["layout"]["element_register_stride"] == 1
    assert _clit(pack(1) + struct.pack("<d", 1.0), 0)["constants"][0]["bits"] == "0x3ff0000000000000"
    output_map = _prsi(pack(4, 1, 2, 3, 4, 5, 1, 3, 2, 1, 7, 1, 1, 9, 2), 100)
    assert output_map["raw_header_tokens"] == [4, 1, 2, 3, 4, 5]
    assert [m["range_count"] for m in output_map["output_maps"]] == [1, 1, 1]
    assert [m["count_offset"] for m in output_map["output_maps"]] == [124, 136, 148]
    assert output_map["output_maps"][2]["output_ranges"][0]["raw_tokens"] == [9, 2]
    boolean_range = output_map["output_maps"][1]["output_ranges"][0]
    assert boolean_range["source_double_start"] == 28 and boolean_range["source_double_stride"] == 4
    assert boolean_range["source_double_count"] == 1 and boolean_range["destination_word_start"] == 7
    assert output_map["structure_complete"] and output_map["mapping_complete"] and not output_map["unassigned_tail_tokens"]
    empty_map = _prsi(pack(0, 0, 0, 0, 0, 0, 0, 0, 0), 0)
    assert all(m["range_count"] == 0 for m in empty_map["output_maps"])
    suffix = _prsi(pack(0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfeedface), 0)
    assert suffix["unassigned_tail_tokens"] == [0xfeedface] and not suffix["mapping_complete"]
    for bad_prsi in (pack(0, 0, 0, 0, 0, 0, 0, 0), pack(0, 0, 0, 0, 0, 0, 0, 0, 1)):
        try:
            _prsi(bad_prsi, 0)
        except ValueError:
            pass
        else:
            raise AssertionError("truncated PRSI map accepted")
    for bad in (pack(0xfffe0200, 0x03000001), pack(0xfffe0200, 0x7ffffffe), b"bad"):
        try:
            decode_bytecode(bad)
        except ValueError:
            pass
        else:
            raise AssertionError("truncated payload accepted")


if __name__ == "__main__":
    selfcheck()
