// Speaks into nothing and prints how long it took: needs no audio hardware.
//
// Board: ESP32S3 Dev Module, Flash Size 16MB, Partition Scheme Custom (partitions.csv beside
// this sketch). For the measured voices write WrenTTS.bin to 0x810000, see the README.
#include <WrenTTS.h>

SET_LOOP_TASK_STACK_SIZE(20 * 1024);  // espeak-ng needs it

WrenTTS tts;

struct Heard {
  uint32_t startUs, firstUs;
  size_t samples;
};

bool onSamples(void* context, const int16_t*, size_t count) {
  Heard& heard = *static_cast<Heard*>(context);
  if (!heard.samples) heard.firstUs = micros() - heard.startUs;
  heard.samples += count;
  return true;  // false would stop the speech
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  if (!tts.begin()) {
    Serial.printf("No speech: %s\n", tts.problem());
    return;
  }
  if (tts.problem()) Serial.printf("Only the voices of espeak-ng: %s\n", tts.problem());

  for (size_t i = 0; i < tts.voiceCount(); ++i) {
    tts.setVoice(tts.voiceName(i));
    for (const char* text : {"Frequency", "Fourteen point two megahertz, upper side band."}) {
      Heard heard = {micros(), 0, 0};
      if (!tts.speak(text, 1.0f, onSamples, &heard)) {
        Serial.printf("%s: %s\n", tts.voice(), tts.problem());
        continue;
      }
      const uint32_t us = micros() - heard.startUs;
      Serial.printf("%s, \"%s\": first samples after %.1f ms, all of the %.2f s made in %.2f s\n", tts.voice(), text,
                    heard.firstUs / 1e3, (double)heard.samples / WrenTTS::SAMPLE_RATE, us / 1e6);
    }
  }
}

void loop() { delay(1000); }
