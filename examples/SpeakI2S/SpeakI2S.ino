// Speaks what you type into the serial monitor, through an I2S amplifier such as the MAX98357A.
// "voice Female" changes the voice.
//
// Board: ESP32S3 Dev Module, Flash Size 16MB, Partition Scheme Custom (partitions.csv beside
// this sketch). For the measured voices write WrenTTS.bin to 0x810000, see the README.
#include <ESP_I2S.h>
#include <WrenTTS.h>

SET_LOOP_TASK_STACK_SIZE(20 * 1024);  // espeak-ng needs it

constexpr int PIN_BCLK = 5, PIN_WS = 6, PIN_DATA = 7;

WrenTTS tts;
I2SClass i2s;

// Waits while the I2S buffer is full, so the speech is made as fast as it is played.
bool play(void*, const int16_t* samples, size_t count) {
  const size_t bytes = count * sizeof(*samples);
  return i2s.write(reinterpret_cast<const uint8_t*>(samples), bytes) == bytes;
}

void say(const char* text) {
  if (!tts.speak(text, 1.0f, play)) Serial.println(tts.problem());
}

void setup() {
  Serial.begin(115200);
  i2s.setPins(PIN_BCLK, PIN_WS, PIN_DATA);
  if (!i2s.begin(I2S_MODE_STD, WrenTTS::SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) Serial.println("I2S did not start");
  if (!tts.begin()) Serial.println("No speech");
  if (tts.problem()) Serial.println(tts.problem());
  for (size_t i = 0; i < tts.voiceCount(); ++i) Serial.printf("voice %s\n", tts.voiceName(i));
  say("Hello. Type something, and I will say it.");
}

void loop() {
  if (!Serial.available()) {
    delay(10);
    return;
  }
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (!line.startsWith("voice ")) {
    say(line.c_str());
  } else if (tts.setVoice(line.c_str() + 6)) {
    say(tts.voice());
  } else {
    Serial.println(tts.problem());
  }
}
