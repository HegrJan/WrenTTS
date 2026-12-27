# Changelog

## 0.1.0

First version, taken out of the HamTRC firmware:

- The Wren engine with two measured voices, Male and Female, in a flash partition: both in `WrenTTS.bin`, or each by itself in `WrenTTS-male.bin` and `WrenTTS-female.bin`.
- espeak-ng for the phonemes, and its own voices when there is no voice partition.
- The voices as text tables, one file per phoneme, in `extras/voices/source`, and `build_voices.py`, which builds the files of the voices from them.
- Examples Timing and SpeakI2S.
