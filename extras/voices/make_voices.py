#!/usr/bin/env python3
"""Makes WrenTTS.bin, the image of the "voices" flash partition, from voice packs.

  make_voices.py WrenTTS.bin Male=male.bin,1.15,1.7,1.06,0,1.2,0,.02 Female=...
      each voice: NAME=PACK,pace,gain,warp,semis,expr,breath,bright (see src/wren_engine.h)
  make_voices.py --check WrenTTS.bin
      checks an image, all checksums included

build_voices.py makes the released image from the tables in source. The layout is read by src/wren_voices.cpp.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import sys
import zlib
from pathlib import Path

PARTITION_SIZE = 0x7F0000  # of the examples: partitions.csv
MAGIC, VERSION = b"WREN", 2
PACK_MAGIC = b"WRV3"
HEAD = struct.Struct("<4sHHIII12x")   # magic, version, voices, size, CRC of the table, CRC of the data
VOICE = struct.Struct("<16sII7f12x")  # name, offset, size, then the numbers of PARAMS
PARAMS = ("pace", "gain", "warp", "semis", "expr", "breath", "bright")


def check_voice(where, name, numbers):
    """The numbers of a voice as floats; ends the program when they or the name are wrong."""
    if not name or not name.isascii() or len(name) > 15:
        sys.exit(f"{where}: the name needs 1 to 15 ASCII characters")
    if len(numbers) != len(PARAMS):
        sys.exit(f"{where}: needs the numbers {','.join(PARAMS)}")
    try:
        return [float(n) for n in numbers]
    except ValueError as error:
        sys.exit(f"{where}: {error}")


def parse_voice(arg):
    name, _, value = arg.partition("=")
    path, *numbers = value.split(",")
    params = check_voice(arg, name, numbers)
    pack = Path(path).read_bytes()
    if pack[:4] != PACK_MAGIC:
        sys.exit(f"{path}: not a voice pack")
    return name, pack, params


def build(voices):
    """The image as bytes, from (name, pack, numbers) of each voice. A pack used by several voices is stored once."""
    start = HEAD.size + VOICE.size * len(voices)
    table, data, places = b"", b"", {}
    for name, pack, params in voices:
        if pack not in places:
            data += bytes(-(start + len(data)) % 16)
            places[pack] = (start + len(data), len(pack))
            data += pack
        table += VOICE.pack(name.encode(), *places[pack], *params)
    data += bytes(-(start + len(data)) % 4)
    size = start + len(data) + len(MAGIC)
    head = HEAD.pack(MAGIC, VERSION, len(voices), size, zlib.crc32(table), zlib.crc32(data))
    return head + table + data + MAGIC


def check(image):
    """Names of the voices; ends the program when the image is not whole."""
    if len(image) < HEAD.size + len(MAGIC):
        sys.exit("too short")
    magic, version, count, size, table_crc, data_crc = HEAD.unpack_from(image)
    if magic != MAGIC or version != VERSION:
        sys.exit("not a voices image of this version")
    start = HEAD.size + VOICE.size * count
    end = size - len(MAGIC)
    if size > min(len(image), PARTITION_SIZE) or end < start:
        sys.exit(f"wrong size: {size} bytes, the partition has {PARTITION_SIZE}")
    if image[end:size] != MAGIC or zlib.crc32(image[HEAD.size:start]) != table_crc or zlib.crc32(image[start:end]) != data_crc:
        sys.exit("damaged")
    names = []
    for i in range(count):
        name, offset, length, *_ = VOICE.unpack_from(image, HEAD.size + VOICE.size * i)
        if offset % 4 or offset < start or offset + length > end or image[offset:offset + 4] != PACK_MAGIC:
            sys.exit(f"voice {i}: no voice pack")
        names.append(name.rstrip(b"\0").decode())
    if len(set(names)) != count:
        sys.exit("two voices of one name")
    return names


def report(names, image):
    size = HEAD.unpack_from(image)[3]
    print(f"{', '.join(names)}: {size} bytes, {100 * size / PARTITION_SIZE:.1f} % of the partition")


def main(args):
    if len(args) == 2 and args[0] == "--check":
        image = Path(args[1]).read_bytes()
    elif len(args) >= 2 and not args[0].startswith("-"):
        image = build([parse_voice(a) for a in args[1:]])
    else:
        sys.exit(__doc__)
    names = check(image)
    if args[0] != "--check":
        Path(args[0]).write_bytes(image)
    report(names, image)


if __name__ == "__main__":
    main(sys.argv[1:])
