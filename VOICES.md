# The voices: origin and licences

`WrenTTS.bin`, `WrenTTS-male.bin`, `WrenTTS-female.bin` and the tables they are built from, `extras/voices/source`, are not covered by the licence of the library. They hold measurements (spectrum, loudness, pitch, noise) of speech made with [Piper](https://github.com/rhasspy/piper) voice models. They hold no recordings. The speakers were changed afterwards, so neither voice is meant to sound like a particular person.

## Male

- Source: speaker `rms` of CMU ARCTIC, http://www.festvox.org/cmu_arctic/, through the Piper model `en_US-arctic-medium`. That model was fine-tuned from `hifi_tts_92` (Hi-Fi TTS, CC BY 4.0).
- Changes: only the pieces that are needed were kept; the frequencies above about 7 kHz, which the recordings lack, were filled with averages from another speaker; the vocal tract is a little shorter and the melody livelier; each phoneme was tuned to be easier to understand (resonances, loudness, length), a boost around 700 Hz that sounded like a can was reduced, and pieces of missing sound pairs and of whole words were added.
- The averages for the high frequencies come from one speaker of LibriTTS-R, http://www.openslr.org/141/, CC BY 4.0, through the Piper model `en_US-libritts_r-medium`. That model was fine-tuned from Piper's `lessac` model, whose recordings are licensed for research only.
- Licence of CMU ARCTIC:

      Carnegie Mellon University
      Copyright (c) 2004
      All Rights Reserved.

      Permission to use, copy, modify, and licence this software and its
      documentation for any purpose, is hereby granted without fee,
      subject to the following conditions:
       1. The code must retain the above copyright notice, this list of
          conditions and the following disclaimer.
       2. Any modifications must be clearly marked as such.
       3. Original authors' names are not deleted.

      THE AUTHORS OF THIS WORK DISCLAIM ALL WARRANTIES WITH REGARD TO
      THIS SOFTWARE, INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
      AND FITNESS, IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY
      SPECIAL, INDIRECT OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
      WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN
      AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
      ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF
      THIS SOFTWARE.

## Female

- Source: the Piper model `en_US-amy-medium`, fine-tuned from `hifi_tts_92` (Hi-Fi TTS, CC BY 4.0).
- Licence: Piper's model card names https://github.com/MycroftAI/mimic3-voices as the source and says "License: See URL". That repository is under CC BY-SA 4.0, but its list of voices does not name Amy. The licence of the original recordings is therefore not confirmed. The data of this voice is offered under CC BY-SA 4.0 as far as that applies.
- Changes: only the pieces that are needed were kept; the vocal tract is a little longer, the pitch two semitones lower and the melody livelier; each phoneme was tuned to be easier to understand (resonances, loudness, length), and pieces of missing sound pairs and of whole words were added.

If you hold rights in any of this and object to its use, please open an issue: the voice will be withdrawn.
