# The voices as tables

`WrenTTS.bin` is built from these text files, with Python 3 and nothing else:

    python extras/voices/build_voices.py WrenTTS.bin

`--voice male` or `--voice female` builds an image with one voice alone. `--packs FOLDER` also writes the pack of each voice by itself.

They are measurements of speech, and not under the licence of the library: see `VOICES.md` in the main folder. Making a voice from new recordings needs other tools, which are not here; `voice_tables.py` writes the tables of a finished pack.

## Rules for all files

UTF-8, columns separated by tabs. Empty lines and lines that begin with `#` are skipped. An error in a table stops the build with the file and the line.

## phonemes/*.tsv: a phoneme and its recorded pieces

The file names are plain ASCII; `phonemes.tsv` tells which phoneme is where. The first line is `phoneme` and its name. Then come:

- `track`: the part of the sound, and the usual level of its pieces in dB: unstressed, unstressed at the end of a phrase, stressed, stressed at the end. Most phonemes have one track, `whole`. Those of two parts (p, b, t, d, k, ɡ, tʃ, dʒ) have `closure` and then `release`.
- `piece`: a stretch cut from a recording, with these columns:
  1. RECORDING.PLACE. Piece 123.3 was spoken right after 123.2, so the engine can use them together without a join. Each number exists once in a voice. Numbers may be missing; the pieces around a gap are then not connected. New pieces need a new recording number.
  2. 1 when stressed.
  3. 1 when at the end of a phrase.
  4. Roughness, 0 to 63: the higher, the less the engine likes the piece. It counts how unsteady the piece is and how badly it was understood.
  5. The left neighbour in the recording, and
  6. the right one. `p<` is the closure of a p, `p>` its release, `_` a pause.
  7. Pitch, as in a frame, or 0.
  8. Level in steps of 0.4 dB.
- A line for every 5 ms of the piece, 1 to 255 of them. A line with only `-` is calculated: it lies on a straight line between the frames before and after it that have numbers, and takes almost no room. The first and the last line of a piece need numbers. These are from 0 to 255:
  - 40 steps of the line spectral frequencies. `codebooks.tsv` tells how far each step lies above the frequency before it, so changing one moves all that follow in the line.
  - Level: 0.4 x - 100 dB.
  - Pitch: 2 ^ (x / 90 + 5.5) Hz; 0 is unvoiced.
  - Noise: the share of noise in the highs, 255 is all.

To leave out a bad piece, delete its `piece` line and the frames below it.

## The other files of a voice

- `voice.tsv`:
  - `name`: up to 15 ASCII characters.
  - `pace`, `gain`: speed and loudness at which the voice is played.
  - `warp`, `semis`, `expr`, `breath`, `bright`: the changes to the speaker, see `src/wren_engine.h`.
  - `order`: line spectral frequencies per frame.
  - `usual_pitch`: log2 of the speaker's usual pitch in Hz.
  - `bias_length`, `bias_pitch_20`, `bias_pitch_50`, `bias_pitch_80`: where the sums of the rules start.
  - `stored_breath`: not used by this version.
- `phonemes.tsv`: name in IPA as espeak-ng writes it, class, 1 for a vowel, usual length of the release in frames, 1 when the burst of the release begins at once instead of swelling, file. The classes, used by the rules: 0 pause, 1 vowel, 2 s t θ, 3 d l n z ð ɾ, 4 h, 5 f p, 6 b m v w, 7 tʃ ʃ, 8 dʒ j ʒ, 9 ɹ, 10 k, 11 ɡ ŋ, 12 n̩ ʔ.
- `rules.tsv`: timing and melody. The weights of all rules that apply to a sound are added up. `apply_rules` in `src/wren_prosody.c` shows what the arguments of each rule are.
- `codebooks.tsv`: what the frequency steps mean.

`shared` has what both voices have in common: `likeness.tsv` (how much sounds differ as neighbours) and `pulse.tsv` (the glottal pulse). A file of the same name in the folder of a voice is used instead.

## Room

The partition of the examples is 97.8 % full. About 186 KB are free: some 4300 frames, or 22 seconds, for both voices together, and more when some of them are calculated. Pieces the engine never chooses can make room. The build stops when the image gets too big.
