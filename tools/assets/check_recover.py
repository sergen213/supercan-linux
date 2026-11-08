#!/usr/bin/env python3
"""Synthetic boundary check, containing no original assets. Run after changes land."""
import struct
from recover import archive, lzss, validate
from mesh import inspect


def rejects(call):
    try:
        call()
    except (ValueError, UnicodeError, struct.error):
        return
    raise AssertionError("unsafe/malformed input accepted")


def literal(data):
    return b"".join(bytes([(1 << len(data[i:i + 8])) - 1]) + data[i:i + 8]
                    for i in range(0, len(data), 8))


def record(name, key, packed, unpacked):
    encoded = bytes(c ^ key for c in name.encode("ascii"))
    return encoded.ljust(32, b"\0") + struct.pack(">II", packed, unpacked)


def main():
    assert lzss(b"\xffabcdefgh", 8) == b"abcdefgh"
    assert lzss(b"\x01A\xee\xf0", 4) == b"AAAA"
    assert lzss(b"\x00\x00\x00", 3) == b"   "
    rejects(lambda: lzss(b"\x00\xee\xf0", 3))  # Engine-preserved tail is not portable.
    rejects(lambda: lzss(b"\x00\xee", 3))
    rejects(lambda: lzss(b"\x01A", 2))
    rejects(lambda: lzss(b"\x01A\xee\xf0", 3))
    content = b"BIND \"x.mdl\";\r\n"
    payload = literal(content)
    wrs3 = b"WRS3" + record("sample.wdl", 0xB5, len(payload), len(content)) + payload
    kind, members = archive(wrs3)
    assert kind == "WRS3" and members[0]["offset"] == 44
    directory = literal(record("sample.wdl", 0xAA, len(payload), len(content)))
    wrs4 = (b"WRS4" + struct.pack(">I", 8 + len(payload)) + payload
            + struct.pack(">II", len(directory), 40) + directory)
    assert archive(wrs4)[1][0]["name"] == "sample.wdl"
    rejects(lambda: archive(wrs4 + b"\0"))
    rejects(lambda: archive(wrs3[:-1]))
    rejects(lambda: archive(b"WRS3" + record("../x.wdl", 0xB5, 1, 1) + b"x"))
    rejects(lambda: archive(wrs3 + wrs3[4:]))
    rejects(lambda: validate(b"DDS " + bytes(124), "x.dds"))
    rejects(lambda: validate(b"OggS", "x.ogg"))
    assert validate(content, "x.wdl")["bind_count"] == 1
    triangle = struct.pack("<3H3Hi3Hi", 0, 1, 2, 65535, 65535, 65535, -1, 65535, 65535, 65535, -1)
    vertices = b"".join(struct.pack("<3fH3f", x, 0, 0, 65535, 0, 0, 1) for x in (0, 1, 2))
    group = struct.pack("<4Bi16s5i", 1, 0, 0, 0, 44 + len(triangle) + len(vertices), bytes(16), 0, 0, 1, 3, 0)
    body = group + triangle + vertices
    header = struct.pack("<4s6I10H", b"MDL7", 0, 0, 1, 48 + len(body), 0, 0, 36, 28, 16, 68, 8, 26, 26, 26, 68, 24)
    assert inspect(header + body)["groups"][0]["triangles"] == 1
    bad = bytearray(header + body)
    struct.pack_into("<H", bad, 92, 3)
    rejects(lambda: inspect(bad))
    world_header = bytearray(164)
    world_header[:4] = b"WMB7"
    struct.pack_into("<II", world_header, 124, 164, 144)
    old = bytearray(136)
    struct.pack_into("<I", old, 0, 3)
    old[60:73] = b"ZBD_KAFA.MDL".ljust(13, b"\0")
    old[73:93] = b"nesne_char_ZBD2".ljust(20, b"\0")
    world = bytes(world_header) + struct.pack("<II", 1, 8) + old
    parsed = validate(world, "world.wmb")["objects"][0]
    assert parsed["filename"] == "ZBD_KAFA.MDL" and parsed["action"] == "nesne_char_ZBD2"
    old[60:93] = b"KARAKTER_ALT_GOLGE.DDS".ljust(33, b"\0")
    world = bytes(world_header) + struct.pack("<II", 1, 8) + old
    parsed = validate(world, "world.wmb")["objects"][0]
    assert parsed["filename"] == "KARAKTER_ALT_GOLGE.DDS" and parsed["action"] == ""
    print("asset recovery boundaries passed")


if __name__ == "__main__":
    main()
