// Tests for the whole way from text to samples: WrenTTS with espeak-ng and the small voice of
// tiny_voice.h. espeak-ng lives in globals, so one WrenTTS serves all tests that speak.
#include "WrenTTS.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "test_runner.h"
#include "tiny_voice.h"

namespace {

uint32_t crc32(const uint8_t* p, size_t n) {
  uint32_t crc = ~0u;
  while (n--) {
    crc ^= *p++;
    for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0);
  }
  return ~crc;
}

constexpr size_t kImageHead = 32, kEntry = 64, kTableCrcAt = 12;

void sign(Bytes& b, size_t voices) { poke(b, kTableCrcAt, crc32(b.data() + kImageHead, voices * kEntry)); }

// An image as make_voices.py writes it, both voices with the same tracks.
Bytes makeImage() {
  const Bytes pack = makePack("æ").bytes;  // as in "sat"
  const uint32_t start = kImageHead + 2 * kEntry, padded = (uint32_t)(pack.size() + 3) / 4 * 4;
  Bytes b = {'W', 'R', 'E', 'N', 2, 0, 2, 0};
  put(b, start + padded + 4);
  b.resize(kImageHead);
  for (const char* name : {"One", "Two"}) {
    char text[16] = {};
    memcpy(text, name, strlen(name));
    b.insert(b.end(), text, text + sizeof(text));
    put(b, start);
    put(b, (uint32_t)pack.size());
    const float warp = name[0] == 'O' ? 1.f : 0.9f;
    for (float x : {1.f, 1.f, warp, 0.f, 1.f, 0.f, 0.f}) put(b, x);  // pace, gain, speaker
    b.insert(b.end(), 12, 0);
  }
  b.insert(b.end(), pack.begin(), pack.end());
  b.resize(start + padded);
  for (char c : {'W', 'R', 'E', 'N'}) b.push_back((uint8_t)c);
  sign(b, 2);
  return b;
}

// Aligned, and of exactly its size, so that a sanitizer sees every read past its end.
struct Image {
  uint8_t* data;
  size_t size;
  explicit Image(const Bytes& b) : data((uint8_t*)malloc(b.size() ? b.size() : 1)), size(b.size()) {
    if (size) memcpy(data, b.data(), size);
  }
  ~Image() { free(data); }
  Image(const Image&) = delete;
};

const char* fault(const Bytes& b) {
  const Image image(b);
  WrenVoices voices;
  const char* why = voices.open(image.data, image.size);
  CHECK((why == nullptr) == (voices.count() > 0));
  return why;
}

WrenTTS& tts() {
  static WrenTTS s_tts;
  static Image s_image(makeImage());
  s_tts.begin(s_image.data, s_image.size);
  return s_tts;
}

struct Heard {
  std::vector<int16_t> samples;
  size_t stopAfter = SIZE_MAX;
  size_t callsAfterStop = 0;
};
bool hear(void* context, const int16_t* samples, size_t count) {
  Heard& h = *static_cast<Heard*>(context);
  if (h.samples.size() >= h.stopAfter) ++h.callsAfterStop;
  h.samples.insert(h.samples.end(), samples, samples + count);
  return h.samples.size() < h.stopAfter;
}
std::vector<int16_t> say(const char* voice, const std::string& text, float speed = 1) {
  Heard h;
  CHECK(tts().setVoice(voice));
  CHECK(tts().speak(text.c_str(), speed, hear, &h));
  CHECK(tts().problem() == nullptr);
  return h.samples;
}
int peak(const std::vector<int16_t>& x) {
  int p = 0;
  for (int16_t s : x) p = std::max(p, abs((int)s));
  return p;
}

}  // namespace

TEST(voices_are_listed) {
  CHECK_EQ(tts().voiceCount(), (size_t)5);
  const char* const names[] = {"One", "Two", "Espeak", "Espeak male", "Espeak female"};
  for (size_t i = 0; i < 5; ++i) CHECK(strcmp(tts().voiceName(i), names[i]) == 0);
  CHECK(tts().voiceName(5) == nullptr);
  CHECK(tts().voiceName(SIZE_MAX) == nullptr);
}

TEST(unknown_voice_keeps_the_old_one) {
  CHECK(tts().setVoice("Two"));
  for (const char* name : {"two", "", (const char*)nullptr}) {
    CHECK(!tts().setVoice(name));
    CHECK(tts().problem() != nullptr);
    CHECK(strcmp(tts().voice(), "Two") == 0);
  }
}

TEST(every_voice_speaks) {
  for (size_t i = 0; i < tts().voiceCount(); ++i) {
    const auto sound = say(tts().voiceName(i), "Sat, at a star.");
    CHECK(sound.size() > WrenTTS::SAMPLE_RATE / 5 && sound.size() < WrenTTS::SAMPLE_RATE * 4);
    CHECK(peak(sound) > 100);
  }
}

TEST(voices_do_not_disturb_each_other) {
  const auto one = say("One", "sat at");
  const auto two = say("Two", "sat at");
  CHECK(one != two);
  say("Espeak male", "sat at");
  CHECK(say("One", "sat at") == one);
  CHECK(say("Two", "sat at") == two);
}

TEST(speaker_lasts_until_the_next_voice) {
  const auto usual = say("One", "sat at");
  wren_speaker_t speaker;
  CHECK(tts().speaker(speaker));
  speaker.semis = 5;
  CHECK(tts().setSpeaker(speaker));
  Heard h;
  CHECK(tts().speak("sat at", 1, hear, &h));
  CHECK(h.samples != usual);
  CHECK(say("One", "sat at") == usual);
  CHECK(tts().setVoice("Espeak"));
  CHECK(!tts().speaker(speaker));
  CHECK(!tts().setSpeaker(speaker));
}

TEST(speed) {
  for (const char* voice : {"One", "Espeak"}) {
    const size_t normal = say(voice, "Sat at a star, at a tar.").size();
    CHECK(say(voice, "Sat at a star, at a tar.", 2).size() < normal * 3 / 4);
    CHECK(say(voice, "Sat at a star, at a tar.", 0.6f).size() > normal * 5 / 4);
    for (float odd : {NAN, 0.f, -1.f}) {  // the normal pace; espeak-ng varies by a few samples
      const size_t size = say(voice, "Sat at a star, at a tar.", odd).size();
      CHECK(size > normal * 99 / 100 && size < normal * 101 / 100);
    }
    for (float far : {INFINITY, 1e30f, 1e-30f}) CHECK(!say(voice, "Sat at a star.", far).empty());
  }
}

// The clauses inside a text, not only the last one, pause by their own mark.
TEST(comma_pauses_shorter_than_full_stop) {
  const size_t stop = say("One", "Sat at a star. At a tar.").size(), none = say("One", "Sat at a star at a tar.").size();
  const size_t comma = say("One", "Sat at a star, at a tar.").size();
  CHECK(comma + WrenTTS::SAMPLE_RATE / 10 < stop);
  CHECK(comma > none + WrenTTS::SAMPLE_RATE / 10);
  for (const char* text : {"Sat at a star; at a tar.", "Sat at a star: at a tar.", "Sat at a star,  at a tar."}) CHECK_EQ(say("One", text).size(), comma);
  for (const char* text : {"Sat at a star! At a tar.", "Sat at a star? At a tar.", "Sat at a star\n\nat a tar."}) CHECK_EQ(say("One", text).size(), stop);
}

TEST(sink_stops_the_speech) {
  for (const char* voice : {"One", "Espeak"}) {
    const auto whole = say(voice, "Sat at a star, at a star, at a star.");
    Heard h;
    h.stopAfter = 1000;
    CHECK(tts().speak("Sat at a star, at a star, at a star.", 1, hear, &h));
    CHECK(h.samples.size() < whole.size() / 2);
    CHECK_EQ(h.callsAfterStop, (size_t)0);
    const size_t again = say(voice, "Sat at a star, at a star, at a star.").size();
    CHECK(again > whole.size() * 99 / 100 && again < whole.size() * 101 / 100);
  }
}

TEST(nothing_to_say) {
  for (const char* voice : {"One", "Espeak"}) for (const char* text : {"", " ", "\n", "...", ", ,"}) CHECK(peak(say(voice, text)) < 100);
  CHECK(!tts().speak(nullptr, 1, hear));
  CHECK(!tts().speak("a", 1, nullptr));
}

// Far more phonemes than one utterance, or the buffer for them, holds: nothing may get lost.
TEST(long_text_is_spoken_whole) {
  const auto times = [](const char* s, int n) { std::string all; while (n--) all += s; return all; };
  for (const char* piece : {"sat at a star ", "sat at a star. ", "sat at a star, "}) {
    const size_t some = say("One", times(piece, 20)).size(), more = say("One", times(piece, 200)).size();
    CHECK(more > some * 8 && more < some * 12);
  }
  const std::string word = times("sa", 2000), digits = times("7", 2000);
  // espeak-ng itself cuts a run of digits this long; what it says must come through.
  CHECK(say("One", word).size() > (size_t)WrenTTS::SAMPLE_RATE * 100);
  CHECK(say("One", digits).size() > (size_t)WrenTTS::SAMPLE_RATE * 10);
}

TEST(odd_text_is_safe) {
  for (const char* text : {"\xff\xfe", "a\xc3", "\xf0\x9f\x98\x80 star", "<s>star</s>", "[[st'A:]]", "a\tstar\r\n\r\nsat", "%s%n"}) {
    for (const char* voice : {"One", "Espeak"}) {
      Heard h;
      CHECK(tts().setVoice(voice));
      CHECK(tts().speak(text, 1, hear, &h));
    }
  }
}

TEST(images_are_checked) {
  const Bytes good = makeImage();
  CHECK(fault(good) == nullptr);
  const auto with = [&](size_t at, auto value, bool signAgain = false) {
    Bytes b = good;
    poke(b, at, value);
    if (signAgain) sign(b, 2);
    return b;
  };
  for (size_t size = 0; size < good.size(); size += size < 200 ? 1 : 997) CHECK(fault(Bytes(good.begin(), good.begin() + (long)size)));
  CHECK(fault(with(0, 'X')));
  CHECK(fault(with(4, (uint16_t)1)));                             // version
  CHECK(fault(with(6, (uint16_t)0xFFFF)));                        // count
  CHECK(fault(with(8, 0xFFFFFFFFu)));                             // size
  CHECK(fault(with(8, 0u)));
  CHECK(fault(with(good.size() - 1, 'X')));                       // closing magic
  CHECK(fault(with(kImageHead, 'X')));                            // table without its checksum
  CHECK(!fault(with(kImageHead, 'X', true)));
  CHECK(fault(with(kImageHead, '\0', true)));                     // no name
  CHECK(fault(with(kImageHead + 16, 2u, true)));                  // offset
  CHECK(fault(with(kImageHead + 16, 0xFFFFFFFCu, true)));
  CHECK(fault(with(kImageHead + 20, 0xFFFFFFFFu, true)));         // size of the tracks
  CHECK(fault(with(kImageHead + 24, 0.f, true)));                 // pace
  CHECK(fault(with(kImageHead + 28, (float)NAN, true)));          // gain
  Bytes unclosed = good;
  memset(unclosed.data() + kImageHead, 'x', 16);
  sign(unclosed, 2);
  CHECK(fault(unclosed));
  WrenVoices voices;
  CHECK(voices.open(nullptr, 1000));
  const Image image(good);
  CHECK(voices.open(image.data + 1, image.size - 1));
}

// make -C extras/tests VOICES=WrenTTS.bin
TEST(released_voices) {
  const char* path = getenv("WREN_VOICES");
  if (!path || !*path) return;
  FILE* f = fopen(path, "rb");
  CHECK(f != nullptr);
  if (!f) return;
  Bytes b;
  uint8_t part[65536];
  while (const size_t n = fread(part, 1, sizeof(part), f)) b.insert(b.end(), part, part + n);
  fclose(f);
  const Image image(b);
  WrenVoices voices;
  CHECK(voices.open(image.data, image.size) == nullptr);
  CHECK(voices.count() > 0);
  std::vector<double> memory(wren_size() / sizeof(double) + 1);
  wren_t* engine = reinterpret_cast<wren_t*>(memory.data());
  for (size_t i = 0; i < voices.count(); ++i) {
    const WrenVoice voice = voices.at(i);
    CHECK(wren_init(engine, voice.tracks, voice.size));
    wren_set_speaker(engine, &voice.speaker);
    const char* rest;
    CHECK(wren_start(engine, "f_ɹ_ˈiː_k_w_ə_n_s_i.", voice.pace, &rest));
    std::vector<int16_t> sound(WrenTTS::SAMPLE_RATE * 3);
    sound.resize(wren_read(engine, sound.data(), sound.size(), voice.gain));
    CHECK(sound.size() > WrenTTS::SAMPLE_RATE / 3 && sound.size() < WrenTTS::SAMPLE_RATE * 1.5);
    CHECK(peak(sound) > 5000);
  }
}
