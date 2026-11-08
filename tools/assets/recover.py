#!/usr/bin/env python3
"""Read-only WRS3/WRS4 recovery; extracted originals remain local, never redistribute."""
import argparse
import collections
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import tempfile

LIMIT = 512 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def lzss(data, expected):
    require(0 <= expected <= LIMIT, "unpacked size exceeds limit")
    # Engine clears only the first 4078 slots to spaces; the final 18 persist.
    ring = bytearray(b" " * 4078 + bytes(18))
    cursor = 4078
    out = bytearray()
    pos = 0
    while pos < len(data):
        flags = data[pos]
        pos += 1
        for bit in range(8):
            if pos == len(data):
                break  # Final flag byte may describe fewer than eight tokens.
            if flags & (1 << bit):
                value = data[pos]
                pos += 1
                out.append(value)
                ring[cursor] = value
                cursor = (cursor + 1) & 4095
            else:
                require(pos + 2 <= len(data), "truncated LZSS pair")
                low, high = data[pos:pos + 2]
                pos += 2
                offset = low | ((high & 240) << 4)
                count = (high & 15) + 3
                require(len(out) + count <= expected, "LZSS output overflow")
                for i in range(count):
                    index = (offset + i) & 4095
                    require(index < 4078 or len(out) > index - 4078,
                            "LZSS references uninitialized/preserved engine ring tail")
                    value = ring[index]
                    out.append(value)
                    ring[cursor] = value
                    cursor = (cursor + 1) & 4095
            require(len(out) <= expected, "LZSS output overflow")
    require(len(out) == expected, "LZSS output length mismatch")
    return bytes(out)


def entry(record, key, offset):
    require(len(record) == 40, "short directory record")
    field = record[:32]
    zero = field.find(b"\0")
    require(zero > 0 and not any(field[zero:]), "missing name terminator or nonzero padding")
    name = bytes(value ^ key for value in field[:zero]).decode("ascii")
    # Observed members are flat ASCII names; reject anything broader until evidenced.
    require(name not in (".", "..") and all(32 < ord(c) < 127 and c not in '/\\:"<>|?*' for c in name), "unsafe member name")
    require(not name.endswith((".", " ")), "nonportable member name")
    stored, unpacked = struct.unpack_from(">II", record, 32)
    require(stored > 0 and unpacked <= LIMIT, "invalid member size")
    return {"name": name, "offset": offset, "stored": stored, "unpacked": unpacked}


def archive(data):
    require(len(data) >= 8, "short archive")
    magic = data[:4]
    members = []
    if magic == b"WRS4":
        directory = struct.unpack_from(">I", data, 4)[0]
        require(8 <= directory <= len(data) - 8, "directory offset outside archive")
        stored, unpacked = struct.unpack_from(">II", data, directory)
        require(directory + 8 + stored == len(data), "directory extent does not end at EOF")
        require(unpacked % 40 == 0, "directory size not divisible by record size")
        records = lzss(data[directory + 8:], unpacked)
        offset = 8
        for pos in range(0, len(records), 40):
            member = entry(records[pos:pos + 40], 0xAA, offset)
            offset += member["stored"]
            require(offset <= directory, "member overlaps directory")
            members.append(member)
        require(offset == directory, "unaccounted archive data or padding")
    elif magic == b"WRS3":
        offset = 4
        while offset < len(data):
            member = entry(data[offset:offset + 40], 0xB5, offset + 40)
            offset += 40 + member["stored"]
            require(offset <= len(data), "member extends beyond archive")
            members.append(member)
    else:
        raise ValueError("not WRS3/WRS4 (save .gen files are not archives)")
    names = [member["name"].casefold() for member in members]
    require(len(names) == len(set(names)), "case-insensitive member collision")
    return magic.decode(), members


def cstring(data):
    return data.split(b"\0", 1)[0].decode("cp1254", errors="backslashreplace")


def validate(data, name):
    """Report validation depth, not an invented decoder for opaque resources."""
    if data[:4] == b"WMB7":
        require(len(data) >= 164, "short WMB7 header")
        lists = list(struct.iter_unpack("<II", data[4:164]))
        for offset, length in lists:
            require((offset == 0) == (length == 0) and offset + length <= len(data), "WMB7 list bounds")
        offset, length = lists[15]
        require(length >= 4, "missing WMB7 objects list")
        count = struct.unpack_from("<I", data, offset)[0]
        require(4 + 4 * count <= length, "WMB7 object index overflow")
        offsets = struct.unpack_from("<" + str(count) + "I", data, offset + 4)
        require(list(offsets) == sorted(set(offsets)), "unordered/duplicate object offsets")
        objects = []
        for i, relative in enumerate(offsets):
            end = offsets[i + 1] if i + 1 < count else length
            require(4 + 4 * count <= relative <= end - 4 <= length - 4, "WMB7 object bounds")
            item = data[offset + relative:offset + end]
            kind = struct.unpack_from("<I", item)[0]
            info = {"type": kind, "bytes": len(item)}
            if kind in (3, 7):
                # Engine 0x1006e4a0 switches old filename/action storage at byte72.
                require(len(item) >= (136 if kind == 3 else 372), "short WMB7 entity")
                fields = ((40, 60), (60, 73), (73, 93)) if kind == 3 else ((40, 73), (73, 106), (106, 139))
                info.update(zip(("name", "filename", "action"), (cstring(item[a:b]) for a, b in fields)))
                if kind == 3:
                    info["raw_filename_action_hex"] = item[60:96].hex()
                    info["legacy_long_filename"] = item[72] != 0
                    if item[72] != 0:
                        info["filename"] = cstring(item[60:92])  # Copy helper limit33 includes forced NUL.
                        info["action"] = ""
                transform = struct.unpack_from("<9f", item, 4)
                require(all(math.isfinite(v) for v in transform), "nonfinite entity transform")
                info["transform"] = transform
            objects.append(info)
        return {"format": "WMB7", "validation": "20 list bounds; object index/record bounds; entity transforms", "lists": lists, "objects": objects}
    if data[:4] == b"MDL7":
        require(len(data) >= 48, "short MDL7 header")
        bones, groups, declared, entity_lump, editor_lump = struct.unpack_from("<5I", data, 8)
        require(declared + entity_lump + editor_lump == len(data), "MDL7 data/lump lengths mismatch")
        bone_stride = struct.unpack_from("<H", data, 28)[0]
        pos = 48 + bones * bone_stride
        require(pos <= declared, "MDL7 bone extent")
        first_group = None
        if groups:
            require(pos + 44 <= declared, "short MDL7 first group")
            size = struct.unpack_from("<I", data, pos + 4)[0]
            require(size >= 44 and pos + size <= declared, "MDL7 first group extent")
            first_group = {"name": cstring(data[pos + 8:pos + 24]), "bytes": size,
                           "skins_uvs_triangles_vertices_frames": struct.unpack_from("<5I", data, pos + 24)}
        return {"format": "MDL7", "validation": "header, data/lump/bone and first-group extents only; group/frame traversal unresolved",
                "bones": bones, "group_count": groups, "first_group": first_group,
                "entity_lump": entity_lump, "editor_lump": editor_lump, "header_hex": data[:48].hex()}
    if data[:4] == b"DDS ":
        require(len(data) >= 128 and struct.unpack_from("<I", data, 4)[0] == 124 and struct.unpack_from("<I", data, 76)[0] == 32, "invalid DDS header")
        height, width = struct.unpack_from("<II", data, 12)
        require(width > 0 and height > 0, "zero DDS dimensions")
        return {"format": "DDS", "validation": "header sizes and dimensions; pixel decoder not run", "width": width, "height": height, "fourcc": cstring(data[84:88])}
    if data[:4] == b"OggS":
        pos = 0
        pages = 0
        while pos < len(data):
            require(pos + 27 <= len(data) and data[pos:pos + 4] == b"OggS" and data[pos + 4] == 0, "invalid Ogg page")
            count = data[pos + 26]
            require(pos + 27 + count <= len(data), "short Ogg lacing table")
            pos += 27 + count + sum(data[pos + 27:pos + 27 + count])
            require(pos <= len(data), "Ogg payload exceeds bounds")
            pages += 1
        return {"format": "Ogg", "validation": "all page/lacing extents; codec and page CRC not checked", "pages": pages}
    if data[:4] == b"RIFF":
        require(len(data) >= 12 and struct.unpack_from("<I", data, 4)[0] + 8 <= len(data), "RIFF length exceeds bounds")
        return {"format": "RIFF/" + cstring(data[8:12]), "validation": "RIFF extent only"}
    if data[:16] == bytes.fromhex("3026b2758e66cf11a6d900aa0062ce6c"):
        require(len(data) >= 30 and 30 <= struct.unpack_from("<Q", data, 16)[0] <= len(data), "ASF header extent")
        return {"format": "ASF", "validation": "header GUID and extent; codec not decoded"}
    if name.lower().endswith(".tga"):
        require(len(data) >= 18, "short TGA")
        ident, cmap, kind = data[:3]
        width, height = struct.unpack_from("<HH", data, 12)
        depth = data[16]
        require(cmap in (0, 1) and kind in (1, 2, 3, 9, 10, 11) and width and height and depth in (8, 16, 24, 32), "invalid TGA header")
        palette_count = struct.unpack_from("<H", data, 5)[0]
        pos = 18 + ident + (palette_count * ((data[7] + 7) // 8) if cmap else 0)
        pixels = width * height
        stride = (depth + 7) // 8
        if kind < 9:
            pos += pixels * stride
        else:
            consumed = 0
            while consumed < pixels:
                require(pos < len(data), "short TGA RLE packet")
                packet = data[pos]
                pos += 1
                count = (packet & 127) + 1
                consumed += count
                require(consumed <= pixels, "TGA RLE overflow")
                pos += stride * (1 if packet & 128 else count)
        require(pos <= len(data), "TGA pixels exceed bounds")
        return {"format": "TGA", "validation": "header and complete pixel/RLE extents", "width": width, "height": height, "trailing_bytes": len(data) - pos}
    if name.lower().endswith(".wdl"):
        text = data.decode("cp1254")
        require(all(c in "\r\n\t" or ord(c) >= 32 for c in text), "nontext WDL")
        return {"format": "WDL", "validation": "windows-1254 printable text", "bind_count": text.count('BIND "')}
    return {"format": "UNKNOWN", "validation": "LZSS size and SHA-256 only", "prefix_hex": data[:32].hex()}


def recover(source, destination=None, directory_only=False):
    require(not source.is_symlink(), "symlink source")
    require(source.stat().st_size <= LIMIT, "archive exceeds limit")
    data = source.read_bytes()
    if data[:4] == b"WDF\0":
        require(destination is None, "WDF is inspection-only; its full record schema is unresolved")
        require(len(data) >= 193 and struct.unpack_from("<I", data, 16)[0] == len(data), "WDF declared extent")
        dib, pixels = struct.unpack_from("<II", data, 169)
        require(dib + 40 <= len(data), "WDF observed DIB pointer bounds")
        size, width, height, planes, depth, compression, image_size, _, _, colors, _ = struct.unpack_from("<IiiHHIIiiII", data, dib)
        require(size == 40 and width > 0 and height > 0 and planes == 1 and depth == 8 and compression == 0,
                "unsupported WDF observed DIB variant")
        require(pixels == dib + 40 + colors * 4 and pixels + ((width + 3) & ~3) * height == len(data),
                "WDF palette/pixel bounds")
        return {"source": str(source), "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                "format": "WDF-NUL", "members": [], "validation": "observed startup DIB only; other records unresolved",
                "observed_dib": {"offset": dib, "pixels_offset": pixels, "width": width, "height": height,
                                 "palette_colors": colors, "image_size_field": image_size}}
    kind, members = archive(data)
    for member in members:
        if not directory_only:
            offset, stored = member["offset"], member["stored"]
            content = lzss(data[offset:offset + stored], member["unpacked"])
            member["sha256"] = hashlib.sha256(content).hexdigest()
            member["structure"] = validate(content, member["name"])
            if destination:
                with (destination / member["name"]).open("xb") as stream:
                    stream.write(content)
    return {"source": str(source), "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(), "format": kind, "members": members}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="one archive or Data directory")
    parser.add_argument("report", type=Path, help="JSON evidence output (must not exist)")
    parser.add_argument("--extract", type=Path, help="new local destination, kept separate per archive")
    parser.add_argument("--directory-only", action="store_true", help="validate directory/bounds without decoding members")
    args = parser.parse_args()
    require(not args.report.exists() and not args.report.is_symlink(), "report already exists")
    require(not (args.extract and args.directory_only), "cannot extract directory-only")
    require(not args.source.is_symlink(), "symlink source")
    require(not (args.source.is_dir() and args.source.resolve() in args.report.resolve().parents),
            "report would modify source directory")
    sources = sorted(args.source.glob("*.gen")) if args.source.is_dir() else [args.source]
    require(bool(sources), "no archives")
    staging = None
    if args.extract:
        require(not args.extract.exists() and not args.extract.is_symlink(), "destination already exists")
        source = args.source.resolve()
        target = args.extract.resolve()
        require(source != target and source not in target.parents and target not in source.parents, "source/destination overlap")
        require(target not in args.report.resolve().parents, "report must remain outside extraction destination")
        args.extract.parent.mkdir(parents=True, exist_ok=True)
        staging = Path(tempfile.mkdtemp(prefix=".wrs-", dir=args.extract.parent))
    try:
        reports = []
        for source in sources:
            destination = staging / source.stem if staging else None
            if destination:
                destination.mkdir()
            reports.append(recover(source, destination, args.directory_only))
        report = {"directory_only": args.directory_only, "archives": reports}
        args.report.parent.mkdir(parents=True, exist_ok=True)
        with args.report.open("x", encoding="utf-8") as stream:
            json.dump(report, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
        if staging:
            os.rename(staging, args.extract)
            staging = None
        print(json.dumps({"archives": len(reports), "members": sum(len(r["members"]) for r in reports), "report": str(args.report)}))
    finally:
        if staging:
            shutil.rmtree(staging)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, UnicodeError, struct.error) as error:
        raise SystemExit(str(error))
