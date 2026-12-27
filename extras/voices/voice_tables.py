#!/usr/bin/env python3
"""Voice packs as text tables, and back. The tables are described in source/README.md.

  voice_tables.py PACK.bin FOLDER NAME=pace,gain,warp,semis,expr,breath,bright
      writes the tables of a pack into FOLDER, e.g. source/male (see src/wren_engine.h for the numbers)

build_voices.py does the way back. The layout of a pack is that of src/wren_internal.h.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import math
import struct
import sys
from pathlib import Path

import make_voices

MAGIC = make_voices.PACK_MAGIC
HEAD = struct.Struct("<4s4HI6f")  # magic, order, phonemes, kinds, rules, bytes of frames, breath, pitch, bias
SECTION_COUNT = 16
HEAD_SIZE = HEAD.size + 4 * SECTION_COUNT
PHONES, RULE_KEYS, RULE_WEIGHTS, FIRST_UNIT, UNITS, LIKENESS, LEVELS, CODEBOOKS, PULSE, FRAMES = range(10)
PHONE = struct.Struct("<10s6B")  # name, class, vowel, track, release, release length, sharp
UNIT = struct.Struct("<IH6B")    # place in the frames, next, length, flags, left, right, pitch, level
NONE_16, NONE_8 = 0xFFFF, 0xFF
STEPS = 256
PULSE_LEN = 512
PI = struct.unpack("<f", struct.pack("<f", math.pi))[0]
NUMBER_MAX = 1000.0  # the engine refuses more

PAUSE = "_"
CALCULATED = "-"  # the line of a frame that is not stored
TRACKS = {"whole": "", "closure": "<", "release": ">"}  # what a kind of track adds to the phoneme's name
# In the order of the enum in src/wren_prosody.c
RULES = ("phone", "phone_stress", "stress", "next_vowel", "left", "right", "class_left", "class_right",
         "word_start", "word_end", "word_both", "vowels_after", "vowels_before", "end", "end_phone",
         "before_pause", "stressed_after", "stressed_before", "stressed_both", "phrase_length",
         "stress_after", "next_vowel_after")
PHONE_RULES = {"phone", "phone_stress", "end_phone"}  # their first argument is a phoneme
VOICE_NUMBERS = make_voices.PARAMS + ("order", "usual_pitch", "bias_length", "bias_pitch_20", "bias_pitch_50",
                                      "bias_pitch_80", "stored_breath")

# Plain names for the files: IPA is trouble in ZIP files, and some systems do not tell a from A
FILE_NAMES = {
    "_": "pause", "aɪ": "ai", "aɪə": "ai-schwa", "aɪɚ": "ai-er", "aʊ": "au", "dʒ": "dzh", "eɪ": "ei",
    "iə": "i-schwa", "iː": "ii", "n̩": "n-syllabic", "oʊ": "ou", "tʃ": "tsh", "uː": "uu", "æ": "ae", "ð": "dh",
    "ŋ": "ng", "ɐ": "a-turned", "ɑː": "aa", "ɑːɹ": "aa-r", "ɔ": "o-open", "ɔɪ": "oi", "ɔː": "oo", "ɔːɹ": "oo-r",
    "ə": "schwa", "əl": "schwa-l", "ɚ": "er", "ɛ": "e-open", "ɛɹ": "e-open-r", "ɜː": "er-long", "ɡ": "g",
    "ɪ": "i-short", "ɪɹ": "i-short-r", "ɹ": "r", "ɾ": "t-flap", "ʃ": "sh", "ʊ": "u-short", "ʊɹ": "u-short-r",
    "ʌ": "uh", "ʒ": "zh", "ʔ": "glottal-stop", "θ": "th", "ᵻ": "i-barred",
}


def file_name(phone):
    if phone in FILE_NAMES:
        return FILE_NAMES[phone] + ".tsv"
    if phone.isascii() and phone.isalnum() and phone.islower():
        return phone + ".tsv"
    return "-".join(f"u{ord(c):04x}" for c in phone) + ".tsv"


# ---- reading tables ----

class Row:
    """A line of a table: its cells, and where it is."""

    def __init__(self, path, line, cells):
        self.path, self.line, self.cells = path, line, cells

    def fail(self, message):
        sys.exit(f"{self.path}:{self.line}: {message}")

    def need(self, count):
        if len(self.cells) != count:
            self.fail(f"{len(self.cells)} columns instead of {count}")
        return self.cells

    def integer(self, i, low, high):
        try:
            value = int(self.cells[i])
        except ValueError:
            value = None
        if value is None or not low <= value <= high:
            self.fail(f"column {i + 1}: {self.cells[i]!r} is not a whole number from {low} to {high}")
        return value

    def number(self, i, low=-NUMBER_MAX, high=NUMBER_MAX):
        try:
            value = float(self.cells[i])
        except ValueError:
            value = math.nan
        if not low <= value <= high:
            self.fail(f"column {i + 1}: {self.cells[i]!r} is not a number from {low:g} to {high:g}")
        return value

    def lookup(self, i, table, what):
        if self.cells[i] not in table:
            self.fail(f"column {i + 1}: unknown {what} {self.cells[i]!r}")
        return table[self.cells[i]]


def read_rows(path):
    """The lines of a table without comments and empty ones."""
    try:
        text = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as error:
        sys.exit(f"{path}: {error}")
    return [Row(path, n, line.split("\t")) for n, line in enumerate(text.split("\n"), 1)
            if line.strip() and not line.startswith("#")]


def need_rows(path, rows, count):
    if len(rows) != count:
        sys.exit(f"{path}: {len(rows)} rows instead of {count}")
    return rows


def read_voice(folder):
    """Name and numbers of voice.tsv."""
    path = Path(folder) / "voice.tsv"
    found = {}
    for row in read_rows(path):
        key, value = row.need(2)
        if key in found or (key != "name" and key not in VOICE_NUMBERS):
            row.fail(f"{key!r} is unknown or there twice")
        found[key] = value if key == "name" else row.number(1)
    for key in ("name",) + VOICE_NUMBERS:
        if key not in found:
            sys.exit(f"{path}: {key} is missing")
    return found


class Phone:
    def __init__(self, row):
        self.row = row
        self.name, *_, self.file = row.need(6)
        self.cls, self.vowel, self.release_len = row.integer(1, 0, 255), row.integer(2, 0, 1), row.integer(3, 0, 255)
        self.sharp = row.integer(4, 0, 1)
        self.kinds = []  # names of its kinds of track
        if not 1 <= len(self.name.encode()) <= 10:
            row.fail("the name needs 1 to 10 bytes")


class Piece:
    def __init__(self, row, kind, kind_name):
        _, place, *_ = row.need(9)
        recording, _, position = place.partition(".")
        if not (recording.isdecimal() and position.isdecimal()):
            row.fail(f"{place!r} is not RECORDING.PLACE")
        self.row, self.kind, self.kind_name = row, kind, kind_name
        self.place = int(recording), int(position)
        self.flags = row.integer(2, 0, 1) | row.integer(3, 0, 1) << 1 | row.integer(4, 0, 63) << 2
        self.left, self.right = row.cells[5:7]
        self.pitch, self.level = row.integer(7, 0, 255), row.integer(8, 0, 255)
        self.frames = []  # as bytes, None when calculated

    def data(self):
        """The frames as the pack has them: a bit for each, 1 when it is stored, then the stored ones."""
        bits = sum(1 << i for i, frame in enumerate(self.frames) if frame is not None)
        return bits.to_bytes((len(self.frames) + 7) // 8, "little") + b"".join(f for f in self.frames if f is not None)


def read_phone(path, phone, frame_size, kinds, levels, pieces):
    """Adds the kinds of track of a phoneme, their levels and their pieces."""
    rows = read_rows(path)
    if not rows or rows[0].cells != ["phoneme", phone.name]:
        sys.exit(f"{path}: does not begin with the line 'phoneme', {phone.name!r}")
    tracks, piece = [], None
    for row in rows[1:]:
        what = row.cells[0]
        if what == "track":
            row.need(6)
            suffix = row.lookup(1, TRACKS, "track")
            tracks.append(row.cells[1])
            kind_name = phone.name + suffix
            if kind_name in kinds:
                row.fail("this track is there twice")
            kinds[kind_name] = len(kinds)
            phone.kinds.append(kind_name)
            levels.append([row.number(i) for i in range(2, 6)])
            piece = None
        elif what == "piece":
            if not tracks or phone.name == PAUSE:
                row.fail("a piece needs a track before it, and the pause has none")
            piece = Piece(row, kinds[phone.kinds[-1]], phone.kinds[-1])
            pieces.append(piece)
        else:
            if piece is None:
                row.fail("a frame needs a piece before it")
            if row.cells == [CALCULATED]:
                piece.frames.append(None)
                continue
            try:
                frame = bytes(map(int, row.need(frame_size)))
            except ValueError:
                row.fail("a frame has whole numbers from 0 to 255")
            piece.frames.append(frame)
    if tracks not in (["whole"], ["closure", "release"]):
        sys.exit(f"{path}: needs the track 'whole', or 'closure' and then 'release'")


def order_pieces(pieces, kinds):
    """Gives every piece its place in the frames and the number of the next one. Returns the frames."""
    by_place = {}
    for piece in pieces:
        if not 1 <= len(piece.frames) <= 255:
            piece.row.fail(f"a piece has 1 to 255 frames, this one {len(piece.frames)}")
        if piece.frames[0] is None or piece.frames[-1] is None:
            piece.row.fail("the first and the last frame of a piece cannot be calculated")
        for side in (piece.left, piece.right):
            if side not in kinds:
                piece.row.fail(f"unknown neighbour {side!r}")
        if piece.place in by_place:
            other = by_place[piece.place].row
            piece.row.fail(f"piece {piece.row.cells[1]} is in {other.path}:{other.line} too")
        by_place[piece.place] = piece
    if not pieces or len(pieces) >= NONE_16:
        sys.exit(f"{len(pieces)} pieces: a voice needs 1 to {NONE_16 - 1}")
    pieces.sort(key=lambda p: (p.kind, p.place))
    for number, piece in enumerate(pieces):
        piece.number = number
    frames = bytearray()
    for (recording, position), piece in sorted(by_place.items()):
        piece.first = len(frames)
        frames += piece.data()
        following = by_place.get((recording, position + 1))
        piece.next = following.number if following else NONE_16
        if following and (piece.right != following.kind_name or following.left != piece.kind_name):
            piece.row.fail(f"piece {piece.row.cells[1]} is a {piece.kind_name!r} before {piece.right!r}, but the next one, "
                           f"{following.row.path}:{following.row.line}, is a {following.kind_name!r} after {following.left!r}")
    return frames


def read_rules(path, phones):
    """Pairs of key and weights, ascending."""
    rules, numbers = {}, {name: i for i, name in enumerate(RULES)}
    for row in read_rows(path):
        row.need(8)
        kind = row.lookup(0, numbers, "rule")
        first = row.lookup(1, phones, "phoneme") if row.cells[0] in PHONE_RULES else row.integer(1, 0, 255)
        key = kind << 24 | first << 16 | row.integer(2, 0, 255) << 8 | row.integer(3, 0, 255)
        if key in rules:
            row.fail("this rule is there twice")
        rules[key] = [row.number(i) for i in range(4, 8)]
    if len(rules) > 0xFFFF:
        sys.exit(f"{path}: too many rules")
    return sorted(rules.items())


def read_likeness(path, kinds):
    rows = read_rows(path)
    names = list(kinds)
    if not rows or rows[0].cells != ["kind"] + names:
        sys.exit(f"{path}: the first row must name all kinds of track in the order of phonemes.tsv")
    table = b""
    for row, name in zip(need_rows(path, rows[1:], len(names)), names):
        if row.need(len(names) + 1)[0] != name:
            row.fail(f"{row.cells[0]!r} where {name!r} belongs")
        table += bytes(row.integer(i, 0, 100) for i in range(1, len(names) + 1))
    return table


def own_or_shared(folder, name):
    own = folder / name
    return own if own.exists() else folder.parent / "shared" / name


def floats(values):
    return struct.pack(f"<{len(values)}f", *values)


def read_tables(folder):
    """The pack that the tables in a folder describe, as bytes."""
    folder = Path(folder)
    voice = read_voice(folder)
    order = int(voice["order"])
    if order != voice["order"] or not 16 <= order <= 40 or order % 2:
        sys.exit(f"{folder / 'voice.tsv'}: the order must be even, from 16 to 40")
    if not 4 < voice["usual_pitch"] < 10:
        sys.exit(f"{folder / 'voice.tsv'}: usual_pitch must be between 4 and 10")

    phones_path = folder / "phonemes.tsv"
    phones = [Phone(row) for row in read_rows(phones_path)]
    numbers = {phone.name: i for i, phone in enumerate(phones)}
    if not phones or phones[0].name != PAUSE or len(numbers) != len(phones):
        sys.exit(f"{phones_path}: must begin with the pause, {PAUSE!r}, and have each phoneme once")
    kinds, levels, pieces = {}, [], []
    for phone in phones:
        read_phone(folder / "phonemes" / phone.file, phone, order + 3, kinds, levels, pieces)
    if len(phones) >= NONE_8 or len(kinds) >= NONE_8:
        sys.exit(f"{phones_path}: too many phonemes")
    if len(phones[0].kinds) != 1:
        phones[0].row.fail("the pause must have the track 'whole'")
    listed = {phone.file for phone in phones}
    for path in sorted((folder / "phonemes").glob("*.tsv")):
        if path.name not in listed:
            sys.exit(f"{path}: not listed in {phones_path}")
    frames = order_pieces(pieces, kinds)

    rules = read_rules(folder / "rules.tsv", numbers)
    codebooks_path = folder / "codebooks.tsv"
    steps = need_rows(codebooks_path, read_rows(codebooks_path), STEPS)
    steps = [[row.number(i, 0, PI) for i in range(len(row.need(order)))] for row in steps]
    pulse_path = own_or_shared(folder, "pulse.tsv")
    pulse = [(row.need(2), row.number(0), row.number(1))[1:]
             for row in need_rows(pulse_path, read_rows(pulse_path), PULSE_LEN)]

    first_unit = [0] * (len(kinds) + 1)
    for piece in pieces:
        first_unit[piece.kind + 1] += 1
    for i in range(len(kinds)):
        first_unit[i + 1] += first_unit[i]

    sections = {
        PHONES: b"".join(PHONE.pack(p.name.encode(), p.cls, p.vowel, kinds[p.kinds[0]],
                                    kinds[p.kinds[1]] if len(p.kinds) > 1 else NONE_8, p.release_len, p.sharp) for p in phones),
        RULE_KEYS: struct.pack(f"<{len(rules)}I", *(key for key, _ in rules)),
        RULE_WEIGHTS: floats([w for _, weights in rules for w in weights]),
        FIRST_UNIT: struct.pack(f"<{len(first_unit)}H", *first_unit),
        UNITS: b"".join(UNIT.pack(p.first, p.next, len(p.frames), p.flags, kinds[p.left], kinds[p.right], p.pitch, p.level)
                        for p in pieces),
        LIKENESS: read_likeness(own_or_shared(folder, "likeness.tsv"), kinds),
        LEVELS: floats([x for four in levels for x in four]),
        CODEBOOKS: floats([row[c] for c in range(order) for row in steps]),
        PULSE: floats([pair[band] for band in range(2) for pair in pulse]),
        FRAMES: bytes(frames),
    }
    places, data = [0] * SECTION_COUNT, bytearray()
    for which in sorted(sections):
        data += bytes(-len(data) % 4)
        places[which] = HEAD_SIZE + len(data)
        data += sections[which]
    head = HEAD.pack(MAGIC, order, len(phones), len(kinds), len(rules), len(frames), voice["stored_breath"],
                     voice["usual_pitch"], *(voice[f"bias_{x}"] for x in ("length", "pitch_20", "pitch_50", "pitch_80")))
    return head + struct.pack(f"<{SECTION_COUNT}I", *places) + bytes(data)


# ---- writing tables ----

def number(x):
    return f"{x:.9g}"  # enough for every 32-bit float


def table(comment, rows):
    lines = [f"# {line}" for line in comment] + ["\t".join(map(str, row)) for row in rows]
    return "\n".join(lines) + "\n"


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode())


def write_shared(folder, name, text):
    """Into the shared folder, or beside the voice when the shared table is another one."""
    shared, own = folder.parent / "shared" / name, folder / name
    if not shared.exists():
        write(shared, text)
    if shared.read_bytes() == text.encode():
        own.unlink(missing_ok=True)
    else:
        write(own, text)


def number_pieces(units):
    """RECORDING.PLACE of every unit: a recording is a run of units that follow one another."""
    followers = {unit[1] for unit in units if unit[1] != NONE_16}
    places = [None] * len(units)
    starts = sorted((i for i in range(len(units)) if i not in followers), key=lambda i: units[i][0])
    for recording, i in enumerate(starts, 1):
        place = 1
        while i != NONE_16:
            places[i] = f"{recording}.{place}"
            place += 1
            i = units[i][1]
    return places


def write_tables(pack, folder, name, params):
    folder = Path(folder)
    if pack[:4] != MAGIC:
        sys.exit("not a voice pack")
    _, order, phone_count, kind_count, rule_count, _, breath, pitch, *bias = HEAD.unpack_from(pack)
    at = struct.unpack_from(f"<{SECTION_COUNT}I", pack, HEAD.size)

    def read(which, code, count):
        return struct.unpack_from(f"<{count}{code}", pack, at[which])

    phones = [PHONE.unpack_from(pack, at[PHONES] + PHONE.size * i) for i in range(phone_count)]
    names = [p[0].rstrip(b"\0").decode() for p in phones]
    kinds = {}
    for name_, p in zip(names, phones):
        if p[4] == NONE_8:
            kinds[p[3]] = name_
        else:
            kinds[p[3]], kinds[p[4]] = name_ + "<", name_ + ">"
    first_unit = read(FIRST_UNIT, "H", kind_count + 1)
    units = [UNIT.unpack_from(pack, at[UNITS] + UNIT.size * i) for i in range(first_unit[-1])]
    places = number_pieces(units)
    levels = read(LEVELS, "f", 4 * kind_count)
    frame_size = order + 3

    values = [*params, order, *map(number, (pitch, *bias, breath))]
    write(folder / "voice.tsv", table(
        ["The voice; ../README.md describes the numbers."],
        [("name", name), *zip(VOICE_NUMBERS, values)]))
    write(folder / "phonemes.tsv", table(
        ["The phonemes, in the order of the pack.", "name, class, vowel, frames of a release, sharp burst, file"],
        [(n, p[1], p[2], p[5], p[6], file_name(n)) for n, p in zip(names, phones)]))

    for name_, p in zip(names, phones):
        rows = [("phoneme", name_)]
        for track, kind in (("whole", p[3]),) if p[4] == NONE_8 else (("closure", p[3]), ("release", p[4])):
            rows.append(("track", track, *map(number, levels[4 * kind:4 * kind + 4])))
            for i in range(first_unit[kind], first_unit[kind + 1]):
                frame, _, length, flags, left, right, unit_pitch, level = units[i]
                rows.append(("piece", places[i], flags & 1, flags >> 1 & 1, flags >> 2, kinds[left], kinds[right], unit_pitch, level))
                start = at[FRAMES] + frame + (length + 7) // 8
                stored = int.from_bytes(pack[at[FRAMES] + frame:start], "little")
                for f in range(length):
                    if stored >> f & 1:
                        rows.append(pack[start:start + frame_size])
                        start += frame_size
                    else:
                        rows.append((CALCULATED,))
        write(folder / "phonemes" / file_name(name_), table(
            ["track, part, usual level: unstressed, unstressed final, stressed, stressed final",
             "piece, recording.place, stressed, final, roughness, left neighbour, right neighbour, pitch, level",
             f"then a line for every 5 ms: {order} frequency steps, level, pitch, noise; or - when it is calculated"], rows))
    listed = {file_name(n) for n in names}
    for path in (folder / "phonemes").glob("*.tsv"):
        if path.name not in listed:
            path.unlink()

    weights = read(RULE_WEIGHTS, "f", 4 * rule_count)
    rules = []
    for i, key in enumerate(read(RULE_KEYS, "I", rule_count)):
        rule, a, b, c = RULES[key >> 24], key >> 16 & 255, key >> 8 & 255, key & 255
        rules.append((rule, names[a] if rule in PHONE_RULES else a, b, c, *map(number, weights[4 * i:4 * i + 4])))
    write(folder / "rules.tsv", table(
        ["Timing and melody: the weights of all rules that apply are added up (see src/wren_prosody.c).",
         "rule, three arguments, log of the length, pitch at 20, 50 and 80 % in octaves"], rules))

    steps = read(CODEBOOKS, "f", order * STEPS)
    write(folder / "codebooks.tsv", table(
        [f"What the frequency steps 0 to 255 (rows) mean for each of the {order} frequencies (columns):",
         "the distance from the frequency before it, in radians per sample; pi is 11025 Hz."],
        [[number(steps[c * STEPS + s]) for c in range(order)] for s in range(STEPS)]))
    pulse = read(PULSE, "f", 2 * PULSE_LEN)
    write_shared(folder, "pulse.tsv", table(
        ["The glottal pulse, sample by sample: lows, highs."],
        [(number(pulse[i]), number(pulse[PULSE_LEN + i])) for i in range(PULSE_LEN)]))
    like = read(LIKENESS, "B", kind_count * kind_count)
    kind_names = [kinds[i] for i in range(kind_count)]
    write_shared(folder, "likeness.tsv", table(
        ["How much the kinds of track differ as neighbours: 0 the same, 100 not alike at all.",
         "p< is the closure of a p, p> its release."],
        [["kind"] + kind_names, *([kind_names[i], *like[kind_count * i:kind_count * (i + 1)]] for i in range(kind_count))]))

    if read_tables(folder) != pack:
        sys.exit(f"{folder}: the tables do not give the same pack")


def main(args):
    if len(args) != 3:
        sys.exit(__doc__)
    name, _, numbers = args[2].partition("=")
    make_voices.check_voice(args[2], name, numbers.split(","))
    write_tables(Path(args[0]).read_bytes(), args[1], name, numbers.split(","))


if __name__ == "__main__":
    main(sys.argv[1:])
