// The image of measured voices (WrenTTS.bin, made by extras/voices/make_voices.py), read where
// it lies: a flash partition mapped into memory, or any other memory.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wren_engine.h"

// One voice of the image. How this speaker is played belongs to its data.
struct WrenVoice {
  const char* name;
  const void* tracks;  // for wren_init
  size_t size;
  wren_speaker_t speaker;
  float pace;  // speed at which it speaks at the normal pace
  float gain;
};

class WrenVoices {
 public:
  // Both return nullptr, or what is wrong; there are no voices then. The image must be
  // aligned to 4 bytes and stay where it is.
  const char* open(const void* image, size_t size);
  // Maps the data partition of this name (ESP32 only).
  const char* openPartition(const char* name);

  size_t count() const { return count_; }
  WrenVoice at(size_t i) const;  // i < count()

 private:
  const uint8_t* image_ = nullptr;
  size_t count_ = 0;
};
