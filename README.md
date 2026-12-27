# WrenTTS

Text to speech for the ESP32-S3: small, quick, and easy to understand. Like the wren, a tiny bird with a loud and clear song.

- Speaks English text of any length, offline, without PSRAM.
- Starts at once: the first sound of a single word comes after about 12 ms, of a long announcement within 40 ms.
- Leaves the processor free: about 14 % of one core at 240 MHz while it speaks.
- Two measured voices, Male and Female, and the voices of espeak-ng as a fallback.
- Voices can be changed: length of the vocal tract, pitch, melody, breath and brightness.

WrenTTS was made for [HamTRC](https://github.com/jewelux/Talking-Remote-Controller-LX1WJ), a talking remote control for amateur radio used by blind operators. Version 0.x: the interface may still change.

## How it works

[espeak-ng](https://github.com/espeak-ng/espeak-ng) turns the text into phonemes. The Wren engine speaks them:

1. Rules learned from recordings give the timing and the melody.
2. A voice is a collection of short pieces measured on recorded speech: spectrum, loudness, pitch and noise every 5 ms. The engine picks the pieces that fit best and joins them.
3. A pulse and noise source sounds them through a filter.

There is no neural network on the device. The engine (`src/wren_engine.h`) is plain C without espeak-ng or Arduino code, so it can also speak phonemes from another source.

## What it needs

- An ESP32-S3 with 16 MB flash, and the Arduino core for ESP32 version 3.x.
- Flash: the two voices take 8.1 MB in a partition of their own, one alone about 4 MB; the library and espeak-ng's English data are part of the program.
- About 20 KB of stack for the task that speaks.

## Installation

1. Download the source code ZIP of the [latest release](https://github.com/HegrJan/WrenTTS/releases) and add it in the Arduino IDE with Sketch, Include Library, Add .ZIP Library. With arduino-cli (setting `library.enable_unsafe_install`):

       arduino-cli lib install --git-url https://github.com/HegrJan/WrenTTS.git#v0.1.0

2. Copy `partitions.csv` from an example into your sketch and choose Flash Size 16MB and Partition Scheme Custom.
3. Download `WrenTTS.bin` from the same release and write it once to its partition:

       esptool --chip esp32s3 --port COM5 --baud 921600 write-flash 0x810000 WrenTTS.bin

   If you want only one voice, take `WrenTTS-male.bin` or `WrenTTS-female.bin` instead and write it to the same place. For one voice the partition may be smaller: 0x420000 bytes are enough. `setVoice` returns false for a voice that is not there.

Without step 3 the library speaks with the voices of espeak-ng.

## Use

```cpp
#include <WrenTTS.h>

SET_LOOP_TASK_STACK_SIZE(20 * 1024);

WrenTTS tts;

// Gets the samples: 16 bits, mono, WrenTTS::SAMPLE_RATE (22050 Hz). Return false to stop.
bool play(void* context, const int16_t* samples, size_t count) {
  // send them to your audio output
  return true;
}

void setup() {
  tts.begin();
  tts.setVoice("Female");
  tts.speak("Hello world.", 1.0f, play);  // 1.0 is the normal speed
}

void loop() {}
```

`speak` returns when the speech is over. To do other things meanwhile, call it in a task of its own.

Changing the speaker of a measured voice:

```cpp
wren_speaker_t speaker;
if (tts.speaker(speaker)) {
  speaker.semis += 2;  // two semitones higher
  tts.setSpeaker(speaker);
}
```

All functions are described in `src/WrenTTS.h`. The examples are Timing, which needs no audio hardware, and SpeakI2S.

## Development

- `make -C extras/tests` runs the tests on Linux.
- `extras/espeak` has the scripts that make the copy of espeak-ng in `src/espeak`; do not edit that copy by hand.
- `extras/voices/source` has the voices as text tables, one file per phoneme. `python extras/voices/build_voices.py WrenTTS.bin` builds the released file from them, with `--voice male` or `--voice female` one voice alone; it needs only Python 3. The tables are described in `extras/voices/source/README.md`.
- To release, name the version in `library.properties` and `CHANGELOG.md` and push the tag, such as `v0.1.0`: CI builds and tests the voices and attaches them to a draft of the release.
- `extras/voices/make_voices.py` packs other voices into a `WrenTTS.bin` and checks such a file.

## Licence

The library is free software under the GNU General Public License, version 3 or later (see `LICENSE`). It contains a modified copy of espeak-ng, which has the same licence. A program that uses the library must be compatible with it.

The voices have licences of their own: see `VOICES.md`.
