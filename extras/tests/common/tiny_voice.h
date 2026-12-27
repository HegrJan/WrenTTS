// A small voice for the tests: a pause, a vowel "a", a stop "t" (closure and release) and a hiss "s".
#pragma once

#include <stdint.h>
#include <string.h>

#include <vector>

constexpr int kOrder = 16;
constexpr int kPhones = 4;
constexpr int kKinds = 5;  // pause, a, t closure, t release, s
constexpr int kUnits = 6;
constexpr int kUnitFrames = 20;
constexpr int kMapBytes = 3;                 // a bit for each frame of a unit
constexpr int kFrameBytes = kOrder + 3;
constexpr int kGap = 4;                      // with gaps, one frame of so many is stored, and the last
constexpr size_t kHeadSize = 104, kSectionsAt = 40;
enum { Phones, RuleKeys, RuleWeights, FirstUnit, Units, Likeness, Levels, Codebooks, Pulse, Frames, SectionCount };

using Bytes = std::vector<uint8_t>;

template <typename T>
void put(Bytes& b, T value) {
  const auto* p = reinterpret_cast<const uint8_t*>(&value);
  b.insert(b.end(), p, p + sizeof(T));
}
template <typename T>
void poke(Bytes& b, size_t at, T value) { memcpy(b.data() + at, &value, sizeof(T)); }

struct Pack {
  Bytes bytes;
  uint32_t section[SectionCount];
};

inline void begin(Pack& p, int section) {
  while (p.bytes.size() % 4) p.bytes.push_back(0);
  p.section[section] = (uint32_t)p.bytes.size();
  poke(p.bytes, kSectionsAt + 4 * (size_t)section, p.section[section]);
}

inline void putPhone(Bytes& b, const char* name, uint8_t cls, bool vowel, uint8_t track, uint8_t release) {
  char text[10] = {};
  memcpy(text, name, strlen(name));
  b.insert(b.end(), text, text + sizeof(text));
  for (uint8_t x : {cls, (uint8_t)vowel, track, release, (uint8_t)4, (uint8_t)0}) b.push_back(x);
}

inline bool isStored(int frame, bool gaps) { return !gaps || frame % kGap == 0 || frame == kUnitFrames - 1; }
inline int storedFrames(bool gaps) {
  int n = 0;
  for (int f = 0; f < kUnitFrames; ++f) n += isStored(f, gaps);
  return n;
}
inline uint32_t unitBytes(bool gaps) { return (uint32_t)(kMapBytes + storedFrames(gaps) * kFrameBytes); }

inline void putUnit(Bytes& b, uint32_t place, uint16_t next, uint8_t left, uint8_t right, bool voiced) {
  put(b, place);
  put(b, next);
  for (uint8_t x : {(uint8_t)kUnitFrames, (uint8_t)0, left, right, (uint8_t)(voiced ? 120 : 0), (uint8_t)150}) b.push_back(x);
}

// vowel: the IPA of the "a", which the text must contain. gaps: frames on a line between others are left out.
inline Pack makePack(const char* vowel = "a", bool gaps = false) {
  Pack p;
  Bytes& b = p.bytes;
  b = {'W', 'R', 'V', '3'};
  for (uint16_t x : {kOrder, kPhones, kKinds, 1}) put(b, x);
  put(b, (uint32_t)kUnits * unitBytes(gaps));
  for (float x : {0.f, 6.8f, -2.5f, 0.f, 0.f, 0.f}) put(b, x);  // breath, pitch, bias: 82 ms a sound
  b.resize(kHeadSize);
  begin(p, Phones);
  putPhone(b, "_", 0, false, 0, 255);
  putPhone(b, vowel, 1, true, 1, 255);
  putPhone(b, "t", 2, false, 2, 3);
  putPhone(b, "s", 3, false, 4, 255);
  begin(p, RuleKeys);
  put(b, (uint32_t)1 << 16);  // the first rule: for phoneme 1
  begin(p, RuleWeights);
  for (float x : {0.2f, 0.f, 0.f, 0.f}) put(b, x);
  begin(p, FirstUnit);
  for (uint16_t x : {0, 0, 2, 3, 4, 6}) put(b, x);
  begin(p, Units);  // "a t" recorded whole, an "a" from inside a phrase, two "s"
  const uint32_t size = unitBytes(gaps);
  putUnit(b, 0, 2, 0, 2, true);
  putUnit(b, size, 0xFFFF, 4, 4, true);
  putUnit(b, 2 * size, 3, 1, 3, false);
  putUnit(b, 3 * size, 0xFFFF, 2, 0, false);
  putUnit(b, 4 * size, 0xFFFF, 1, 1, false);
  putUnit(b, 5 * size, 0xFFFF, 0, 1, false);
  begin(p, Likeness);
  for (int i = 0; i < kKinds * kKinds; ++i) b.push_back(i % (kKinds + 1) ? 100 : 0);
  begin(p, Levels);
  for (int i = 0; i < kKinds * 4; ++i) put(b, 60.f);
  begin(p, Codebooks);
  for (int c = 0; c < kOrder; ++c) for (int i = 0; i < 256; ++i) put(b, 0.1f + 0.0006f * (float)i);
  begin(p, Pulse);
  for (int i = 0; i < 1024; ++i) put(b, i == 256 ? 1.f : 0.f);
  begin(p, Frames);
  for (int unit = 0; unit < kUnits; ++unit) {
    uint32_t map = 0;
    for (int f = 0; f < kUnitFrames; ++f) map |= (uint32_t)isStored(f, gaps) << f;
    for (int i = 0; i < kMapBytes; ++i) b.push_back((uint8_t)(map >> (8 * i)));
    for (int f = 0; f < kUnitFrames; ++f) {
      if (!isStored(f, gaps)) continue;
      for (int c = 0; c < kOrder; ++c) b.push_back((uint8_t)(100 + 9 * ((unit + c) % 5) + f));
      b.push_back((uint8_t)(212 - f));                 // level: -15 dB, falling
      b.push_back((uint8_t)(unit < 2 ? 110 + f : 0));  // pitch
      b.push_back((uint8_t)(20 + f));                  // noise
    }
  }
  return p;
}
