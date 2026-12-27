// WrenTTS: text to speech for the ESP32-S3, with a clear voice and a quick start.
//
// espeak-ng turns text into phonemes; the Wren engine (wren_engine.h) speaks them with a voice
// measured on recordings, which lies in a flash partition. Without that partition espeak-ng
// speaks with its own voices.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wren_engine.h"
#include "wren_voices.h"

// Use one object only: espeak-ng keeps its state in globals. Not safe to call from two tasks at
// once. The task that calls begin() and speak() needs about 20 KB of stack.
class WrenTTS {
 public:
  static constexpr int SAMPLE_RATE = WREN_SAMPLE_RATE;  // 22050 Hz, 16 bits, mono

  // Takes the samples as they are made, at most 256 of a measured voice at a time.
  // false stops the speech.
  using Sink = bool (*)(void* context, const int16_t* samples, size_t count);

  WrenTTS() = default;
  WrenTTS(const WrenTTS&) = delete;
  WrenTTS& operator=(const WrenTTS&) = delete;

  // Starts espeak-ng and opens the voices in this flash partition. True when it can speak,
  // if only with the voices of espeak-ng; problem() then tells why.
  bool begin(const char* partition = "voices");
  // The same with a voice image anywhere in memory, aligned to 4 bytes. It is not copied.
  bool begin(const void* image, size_t size);

  // What went wrong last in begin(), setVoice() or speak(); nullptr when nothing did.
  const char* problem() const { return problem_; }

  // The measured voices first, then "Espeak", "Espeak male" and "Espeak female".
  size_t voiceCount() const;
  const char* voiceName(size_t i) const;  // nullptr when there is no such voice
  // Takes effect with the next speak(). False when there is no such voice; the one before
  // stays. After begin() it is the first of the list.
  bool setVoice(const char* name);
  const char* voice() const { return voiceName(voice_); }

  // How the speaker of a measured voice sounds. setSpeaker lasts until the next setVoice;
  // false for a voice of espeak-ng.
  bool speaker(wren_speaker_t& out) const;
  bool setSpeaker(const wren_speaker_t& speaker);

  // Speaks UTF-8 text of any length and returns when all samples went to the sink, or it
  // stopped the speech. speed 1 is the normal pace, 2 twice as fast. False when it cannot speak.
  bool speak(const char* text, float speed, Sink sink, void* context = nullptr);

 private:
  struct Output {
    Sink sink;
    void* context;
  };

  bool start(const char* fault);
  bool fail(const char* problem);
  bool isMeasured(size_t voice) const { return voice < voices_.count(); }
  bool useEspeakVoice(const char* name);
  bool openMeasured(const WrenVoice& voice);
  bool speakEspeak(const char* text, float speed, Output out);
  bool speakMeasured(const char* text, float speed, Output out);
  bool speakPhonemes(const char* ipa, const WrenVoice& voice, float speed, Output out);

  static constexpr size_t PHONEMES_SIZE = 1536;

  WrenVoices voices_;
  size_t voice_ = 0;
  wren_speaker_t speaker_ = {1, 0, 1, 0, 0};
  bool started_ = false;
  bool speakerChanged_ = false;
  const char* problem_ = nullptr;
  const char* espeakVoice_ = nullptr;  // the one espeak-ng has loaded
  wren_t* engine_ = nullptr;           // allocated with the first measured voice, then kept
  const void* tracks_ = nullptr;       // the voice engine_ is open with
  char phonemes_[PHONEMES_SIZE];
};
