#!/usr/bin/env python3
"""Bounded MDL7 mesh/frame inspection; does not execute scripts or convert assets."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
from recover import require, cstring


def inspect(data):
    require(data[:4] == b"MDL7" and len(data) >= 48, "not MDL7")
    bones, groups, end, ent, med = struct.unpack_from("<5I", data, 8)
    strides = struct.unpack_from("<10H", data, 28)
    bone_s, skin_s, color_s, material_s, uv_s, tri_s, vert_s, framevert_s, matrix_s, frame_s = strides
    require(end + ent + med == len(data), "MDL7 data/lump extents")
    require(bone_s >= 16 and skin_s == 28 and uv_s == 8 and tri_s in (16, 26) and vert_s == 26 and framevert_s == 26 and matrix_s == 68 and frame_s == 24,
            "unsupported MDL7 record widths")
    pos = 48
    for i in range(bones):
        require(pos + bone_s <= end, "bone bounds")
        parent = struct.unpack_from("<H", data, pos)[0]
        require(parent == 65535 or parent < bones, "bone parent index")
        pos += bone_s
    output = []
    material_count = 0
    for _ in range(groups):
        start = pos
        require(pos + 44 <= end, "group bounds")
        kind, deformers, weights, unused, size, name, nskin, nuv, ntri, nvert, nframe = struct.unpack_from("<4Bi16s5i", data, pos)
        require(kind == 1 and size >= 44 and min(nskin, nuv, ntri, nvert, nframe) >= 0 and start + size <= end, "group metadata")
        material_count += nskin
        pos += 44
        skins = []
        for _ in range(nskin):
            require(pos + 28 <= end, "skin header bounds")
            typ = data[pos]
            width, height = struct.unpack_from("<II", data, pos + 4)
            skin = {"type": typ, "width": width, "height": height, "name": cstring(data[pos + 12:pos + 28])}
            pos += 28
            base = typ & 15
            if base == 7:
                zero = data.find(b"\0", pos, end)
                require(zero >= pos and zero - pos + 1 == width, "external skin name extent")
                skin["external"] = cstring(data[pos:zero])
                pos = zero + 1
            elif base == 6:
                require(data[pos:pos + 4] == b"DDS ", "embedded DDS magic")
                pos += width
            elif base == 1:
                require(width < nskin, "skin reference index")
            elif base in (0, 2, 3, 4, 5, 8, 10, 11, 12, 13):
                depth = {0: 1, 2: 2, 3: 2, 4: 3, 5: 4}[base & 7]
                pixels = width * height
                if base & 8:
                    pixels += sum((width >> level) * (height >> level) for level in (1, 2, 3))
                pos += pixels * depth
            else:
                raise ValueError("unsupported skin type " + str(typ))
            if typ & 16:
                require(color_s == 16 and material_s == 68, "material widths")
                pos += material_s
            if typ & 32:
                require(pos + 4 <= end, "effect length bounds")
                length = struct.unpack_from("<I", data, pos)[0]
                pos += 4 + length
            require(pos <= end, "skin payload bounds")
            skins.append(skin)
        uv_offset = pos
        pos += nuv * uv_s
        triangle_offset = pos
        pos += ntri * tri_s
        vertex_offset = pos
        pos += nvert * vert_s
        require(pos <= end, "mesh table bounds")
        for i in range(nuv):
            require(all(math.isfinite(v) for v in struct.unpack_from("<2f", data, uv_offset + i * uv_s)), "nonfinite UV")
        for i in range(ntri):
            tri = triangle_offset + i * tri_s
            require(all(index < nvert for index in struct.unpack_from("<3H", data, tri)), "triangle vertex index")
            for skinset in ((tri + 6, tri + 16) if tri_s == 26 else (tri + 6,)):
                indices = struct.unpack_from("<3H", data, skinset)
                material = struct.unpack_from("<i", data, skinset + 6)[0]
                if material != -1 and indices != (65535, 65535, 65535):
                    require(all(index < nuv for index in indices), "active triangle UV index")
                require(material == -1 or 0 <= material < material_count, "triangle skin index")
        vertices = [struct.unpack_from("<3f", data, vertex_offset + i * vert_s) for i in range(nvert)]
        require(all(math.isfinite(value) for vertex in vertices for value in vertex), "nonfinite vertex")
        frames = []
        for _ in range(nframe):
            require(pos + frame_s <= end, "frame header bounds")
            name = cstring(data[pos:pos + 16])
            replaced, matrices = struct.unpack_from("<II", data, pos + 16)
            pos += frame_s
            require(pos + replaced * framevert_s + matrices * matrix_s <= end, "frame payload bounds")
            for i in range(replaced):
                index = struct.unpack_from("<H", data, pos + i * framevert_s + 12)[0]
                require(index < nvert, "frame replacement vertex index")
            pos += replaced * framevert_s
            for i in range(matrices):
                index = struct.unpack_from("<H", data, pos + i * matrix_s + 64)[0]
                require(index < bones, "frame matrix bone index")
            pos += matrices * matrix_s
            frames.append({"name": name, "replaced_vertices": replaced, "bone_matrices": matrices})
        require(pos == start + size, "group payload does not match group size")
        deformer_info = []
        for _ in range(deformers):
            require(pos + 16 <= end, "deformer header bounds")
            version, typ, _, _, group, elements, size = struct.unpack_from("<4B3i", data, pos)
            begin = pos
            require(version == 0 and typ == 0 and 0 <= group < groups and elements >= 0 and size >= 16 and pos + size <= end,
                    "deformer metadata")
            pos += 16
            for _ in range(elements):
                require(pos + 28 <= end, "deformer element bounds")
                bone = struct.unpack_from("<i", data, pos)[0]
                count = struct.unpack_from("<i", data, pos + 24)[0]
                require(0 <= bone < bones and count >= 0 and pos + 28 + count * 8 <= end, "deformer bone/weight bounds")
                pos += 28
                for _ in range(count):
                    vertex, weight = struct.unpack_from("<if", data, pos)
                    require(0 <= vertex < nvert and math.isfinite(weight), "deformer vertex/weight")
                    pos += 8
            require(pos == begin + size, "deformer declared size mismatch")
            deformer_info.append({"bytes": size, "elements": elements})
        output.append({"skins": skins, "uvs": nuv, "triangles": ntri, "vertices": nvert,
                       "uv_offset": uv_offset, "triangle_offset": triangle_offset, "vertex_offset": vertex_offset,
                       "first_vertex": vertices[0] if vertices else None,
                       "first_triangle_hex": data[triangle_offset:triangle_offset + tri_s].hex() if ntri else None,
                       "bounds": [[min(v[axis] for v in vertices), max(v[axis] for v in vertices)] for axis in range(3)] if vertices else None,
                       "frames": frames, "deformers": deformer_info, "max_weights": weights})
    require(pos == end, "unaccounted MDL7 body")
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(), "bones": bones,
            "strides": strides, "groups": output, "entity_lump": ent, "editor_lump": med}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    require(not args.source.is_symlink(), "symlink source")
    require(not args.report.exists() and not args.report.is_symlink(), "report already exists")
    require(not (args.source.is_dir() and args.source.resolve() in args.report.resolve().parents),
            "report would modify source directory")
    files = sorted(p for p in args.source.iterdir() if p.suffix.lower() == ".mdl") if args.source.is_dir() else [args.source]
    reports = {}
    for file in files:
        require(not file.is_symlink(), "symlink model")
        try:
            data = file.read_bytes()
            if data[:4] == b"MDL4":
                reports[file.name] = {"format": "MDL4", "validation": "magic only; mesh parser not recovered",
                                     "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            else:
                reports[file.name] = inspect(data)
        except (ValueError, struct.error) as error:
            raise ValueError(str(file) + ": " + str(error)) from error
    with args.report.open("x", encoding="utf-8") as stream:
        json.dump(reports, stream, indent=2)
        stream.write("\n")
    print(json.dumps({"models": len(reports), "report": str(args.report)}))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, struct.error) as error:
        raise SystemExit(str(error))
