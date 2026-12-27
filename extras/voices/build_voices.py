#!/usr/bin/env python3
"""Builds WrenTTS.bin, the image of the "voices" flash partition, from the tables in source.

  build_voices.py [WrenTTS.bin] [--voice male|female] [--packs FOLDER]
      --voice builds an image with this voice alone
      --packs also writes the pack of each voice by itself: male.bin, female.bin

Needs only Python 3. The tables are described in source/README.md.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path

import make_voices
import voice_tables

SOURCE = Path(__file__).resolve().parent / "source"
VOICES = ("male", "female")  # folders, in the order of the image


def main():
    parser = argparse.ArgumentParser(description="Builds WrenTTS.bin from the tables in source.")
    parser.add_argument("image", nargs="?", type=Path, default=Path("WrenTTS.bin"))
    parser.add_argument("--voice", choices=VOICES, help="only this voice")
    parser.add_argument("--packs", type=Path, metavar="FOLDER", help="also write the pack of each voice there")
    parser.add_argument("--source", type=Path, default=SOURCE, help="folder of the tables")
    args = parser.parse_args()

    voices, packs = [], {}
    for folder in [args.voice] if args.voice else VOICES:
        voice = voice_tables.read_voice(args.source / folder)
        params = [voice[p] for p in make_voices.PARAMS]
        make_voices.check_voice(folder, voice["name"], params)
        packs[folder] = voice_tables.read_tables(args.source / folder)
        voices.append((voice["name"], packs[folder], params))
    image = make_voices.build(voices)
    names = make_voices.check(image)

    args.image.write_bytes(image)
    if args.packs:
        args.packs.mkdir(parents=True, exist_ok=True)
        for folder, pack in packs.items():
            (args.packs / f"{folder}.bin").write_bytes(pack)
    make_voices.report(names, image)


if __name__ == "__main__":
    main()
