// Tests for the engine, with the small voice of tiny_voice.h.
#include "wren_engine.h"

#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "test_runner.h"
#include "tiny_voice.h"

namespace {

struct Free {
  void operator()(void* p) const { ::operator delete(p); }
};
// A synthesizer; the pack is copied, so that a sanitizer sees every read past its end.
struct Voice {
  std::unique_ptr<void, Free> memory{::operator new(wren_size())};
  std::unique_ptr<uint32_t[]> pack;
  bool opened;

  explicit Voice(const Bytes& b) : pack(new uint32_t[(b.size() + 3) / 4]) {
    if (!b.empty()) memcpy(pack.get(), b.data(), b.size());
    opened = wren_init(get(), pack.get(), b.size());
  }
  wren_t* get() { return static_cast<wren_t*>(memory.get()); }
};

std::vector<int16_t> readAll(wren_t* v, size_t block = 256, float gain = 1) {
  std::vector<int16_t> out, part(block);
  while (const size_t n = wren_read(v, part.data(), block, gain)) out.insert(out.end(), part.begin(), part.begin() + (long)n);
  return out;
}
std::vector<int16_t> speak(wren_t* v, const char* ipa, float speed = 1, float gain = 1) {
  const char* rest;
  return wren_start(v, ipa, speed, &rest) ? readAll(v, 256, gain) : std::vector<int16_t>();
}
double level(const std::vector<int16_t>& x) {
  double sum = 0;
  for (int16_t s : x) sum += (double)s * s;
  return x.empty() ? 0 : sqrt(sum / (double)x.size());
}
bool opens(const Bytes& b) { return Voice(b).opened; }

}  // namespace

TEST(speaks) {
  Voice voice(makePack().bytes);
  CHECK(voice.opened);
  const auto sound = speak(voice.get(), "s_ˈa_t.");
  CHECK(sound.size() > WREN_SAMPLE_RATE / 10 && sound.size() < WREN_SAMPLE_RATE);
  CHECK(level(sound) > 50);
}

TEST(same_words_same_sound_in_any_block_size) {
  Voice voice(makePack().bytes);
  const auto once = speak(voice.get(), "a_t s_a.");
  speak(voice.get(), "s_s_s.");
  CHECK(speak(voice.get(), "a_t s_a.") == once);
  const char* rest;
  CHECK(wren_start(voice.get(), "a_t s_a.", 1, &rest));
  CHECK(readAll(voice.get(), 7) == once);
}

TEST(speed_and_gain) {
  Voice voice(makePack().bytes);
  const auto normal = speak(voice.get(), "a_t_a_s.");
  CHECK(speak(voice.get(), "a_t_a_s.", 2).size() < normal.size() * 3 / 4);
  CHECK(speak(voice.get(), "a_t_a_s.", 0.5f).size() > normal.size() * 4 / 3);
  CHECK(speak(voice.get(), "a_t_a_s.", NAN).size() == normal.size());
  CHECK(speak(voice.get(), "a_t_a_s.", -1).size() == normal.size());
  // Low enough to stay below the limiter.
  const double quiet = level(speak(voice.get(), "a_t_a_s.", 1, 0.01f)), louder = level(speak(voice.get(), "a_t_a_s.", 1, 0.02f));
  CHECK(quiet > 0 && louder > 1.8 * quiet && louder < 2.2 * quiet);
  for (int16_t s : speak(voice.get(), "a_t_a_s.", 1, 1e6f)) CHECK(s > -32768);
}

// The longest quiet stretch between sounds, in blocks of 5 ms
size_t innerPause(const std::vector<int16_t>& x) {
  std::vector<int> peaks;
  for (size_t i = 0; i + 110 <= x.size(); i += 110) {
    int peak = 0;
    for (size_t j = i; j < i + 110; j++) peak = std::max(peak, abs(x[j]));
    peaks.push_back(peak);
  }
  const int loudest = peaks.empty() ? 0 : *std::max_element(peaks.begin(), peaks.end());
  size_t longest = 0, run = 0;
  bool spoken = false;
  for (int peak : peaks) {
    if (peak < loudest / 10) { run++; continue; }
    if (spoken) longest = std::max(longest, run);
    spoken = true;
    run = 0;
  }
  return longest;
}

TEST(fast_speech_takes_the_time_from_the_pauses) {
  Voice voice(makePack().bytes);
  const char* words = "a_a_a_a_a_a. a_a_a_a_a_a.";
  const auto usual = speak(voice.get(), words, 1.15f), fast = speak(voice.get(), words, 2.3f);
  CHECK(innerPause(usual) > 30);
  CHECK(innerPause(fast) < innerPause(usual) * 2 / 5);
  CHECK(fast.size() > usual.size() * 45 / 100 && fast.size() < usual.size() * 6 / 10);
}

// The steepest rise in dB from one stretch of 2 ms to the next, after the first quarter: not that from the silence before
double steepestRise(const std::vector<int16_t>& x) {
  const size_t n = 44;
  double most = 0;
  for (size_t i = x.size() / 4; i + 2 * n <= x.size(); i += 4) {
    double before = 1, after = 1;
    for (size_t j = i; j < i + n; j++) { before += (double)x[j] * x[j]; after += (double)x[j + n] * x[j + n]; }
    most = std::max(most, 10 * log10(after / before));
  }
  return most;
}

TEST(sharp_burst_begins_at_once) {
  Pack p = makePack();
  const size_t sharp = p.section[Phones] + 2 * 16 + 15;  // of the "t"
  const auto usual = speak(Voice(p.bytes).get(), "a_t_a.");
  p.bytes[sharp] = 1;
  CHECK(speak(Voice(p.bytes).get(), "a_t_a.") == usual);  // no rise, nothing to sharpen
  for (int f = 0; f < kUnitFrames; ++f) {                 // a quiet closure
    p.bytes[p.section[Frames] + 2 * unitBytes(false) + kMapBytes + (size_t)(f * kFrameBytes) + kOrder] = 130;
  }
  const double at_once = steepestRise(speak(Voice(p.bytes).get(), "s_t_a."));
  p.bytes[sharp] = 0;
  const double swelling = steepestRise(speak(Voice(p.bytes).get(), "s_t_a."));
  CHECK(at_once > swelling + 5);
}

TEST(speaker_out_of_range_is_held) {
  Voice voice(makePack().bytes);
  for (float x : {-1e9f, -30.f, 0.f, 0.93f, 1.06f, 30.f, 1e9f, NAN, INFINITY}) {
    const wren_speaker_t speaker = {x, x, x, x, x};
    wren_set_speaker(voice.get(), &speaker);
    CHECK(!speak(voice.get(), "s_a_t_a.").empty());
  }
}

TEST(block_size_does_not_matter_at_a_rate_of_its_own) {
  Voice voice(makePack().bytes);
  for (float warp : {0.8f, 0.93f, 1.06f, 1.25f}) {
    const wren_speaker_t speaker = {warp, 0, 1, 0, 0};
    wren_set_speaker(voice.get(), &speaker);
    const auto once = speak(voice.get(), "a_t s_a.");
    const char* rest;
    CHECK(wren_start(voice.get(), "a_t s_a.", 1, &rest));
    CHECK(readAll(voice.get(), 7) == once);
  }
}

TEST(new_speaker_ends_the_utterance) {
  Voice voice(makePack().bytes);
  const char* rest;
  int16_t part[100];
  for (float warp : {0.8f, 1.25f, 1.f}) {
    CHECK(wren_start(voice.get(), "a_t s_a.", 1, &rest));
    CHECK_EQ(wren_read(voice.get(), part, 100, 1), (size_t)100);
    const wren_speaker_t speaker = {warp, 0, 1, 0, 0};
    wren_set_speaker(voice.get(), &speaker);
    CHECK_EQ(wren_read(voice.get(), part, 100, 1), (size_t)0);
    CHECK(!speak(voice.get(), "a_t s_a.").empty());
  }
}

TEST(nothing_to_say) {
  Voice voice(makePack().bytes);
  const char* rest = "x";
  for (const char* ipa : {"", " ", "...", "|, _", "ˈ", "q", "q,q,q."}) {
    CHECK(!wren_start(voice.get(), ipa, 1, &rest));
    CHECK(rest == nullptr);
    CHECK_EQ(readAll(voice.get()).size(), (size_t)0);
  }
  CHECK(!wren_start(voice.get(), nullptr, 1, &rest));
}

TEST(long_text_goes_on_after_a_word) {
  Voice voice(makePack().bytes);
  std::string ipa;
  for (int i = 0; i < 300; ++i) ipa += "s_a_t ";
  for (float speed : {0.25f, 1.f, 4.f}) {
    int parts = 0;
    for (const char* rest = ipa.c_str(); rest; ++parts) {
      const char* from = rest;
      if (!wren_start(voice.get(), from, speed, &rest)) break;
      CHECK(!rest || (rest > from && (*rest == ' ' || *rest == '\0')));
      CHECK(!readAll(voice.get()).empty());
    }
    CHECK(parts > 2);
  }
}

TEST(long_word_and_many_pauses_end) {
  Voice voice(makePack().bytes);
  std::string word, pauses;
  for (int i = 0; i < 1000; ++i) { word += "a_"; pauses += "a,q,"; }
  for (const std::string& ipa : {word, pauses}) {
    size_t left = ipa.size();
    for (const char* rest = ipa.c_str(); rest;) {
      if (!wren_start(voice.get(), rest, 1, &rest)) break;
      const size_t now = rest ? strlen(rest) : 0;
      CHECK(now < left);
      left = now;
    }
    CHECK_EQ(left, (size_t)0);
  }
}

TEST(refuses_what_is_no_pack) {
  const Pack p = makePack();
  const char* rest;
  Voice none(Bytes{});
  CHECK(!none.opened);
  CHECK(!wren_start(none.get(), "a", 1, &rest));
  CHECK_EQ(readAll(none.get()).size(), (size_t)0);
  CHECK(!wren_init(none.get(), nullptr, 1000));
  for (size_t size : {(size_t)4, kHeadSize - 1, kHeadSize, p.bytes.size() / 2, p.bytes.size() - 1}) {
    CHECK(!opens(Bytes(p.bytes.begin(), p.bytes.begin() + (long)size)));
  }
  Voice whole(p.bytes);
  CHECK(!wren_init(whole.get(), reinterpret_cast<uint8_t*>(whole.pack.get()) + 1, p.bytes.size() - 1));
}

TEST(refuses_wrong_links) {
  const Pack p = makePack();
  const auto with = [&](size_t at, auto value) { Bytes b = p.bytes; poke(b, at, value); return b; };
  CHECK(opens(p.bytes));
  CHECK(!opens(with(0, 'X')));
  CHECK(!opens(with(4, (uint16_t)14)));       // order
  CHECK(!opens(with(4, (uint16_t)17)));
  CHECK(!opens(with(4, (uint16_t)42)));
  CHECK(!opens(with(8, (uint16_t)0)));        // kinds of track
  CHECK(!opens(with(12, 0xFFFFFFFFu)));       // frames
  CHECK(!opens(with(20, (float)NAN)));        // pitch
  CHECK(!opens(with(24, (float)INFINITY)));   // bias
  for (size_t i = 0; i < SectionCount; ++i) {
    CHECK(!opens(with(kSectionsAt + 4 * i, p.section[i] + 1)));
    CHECK(!opens(with(kSectionsAt + 4 * i, 0u)));
    CHECK(!opens(with(kSectionsAt + 4 * i, 0xFFFFFFFCu)));
  }
  CHECK(!opens(with(p.section[Phones] + 16 + 12, (uint8_t)kKinds)));  // track of "a"
  CHECK(!opens(with(p.section[Phones] + 32 + 13, (uint8_t)kKinds)));  // release of "t"
  CHECK(!opens(with(p.section[FirstUnit] + 4, (uint16_t)5)));         // not ascending
  CHECK(!opens(with(p.section[Units], kUnits * unitBytes(false) - 1)));
  CHECK(!opens(with(p.section[Units] + 5 * 12, 5 * unitBytes(false) + 1)));
  CHECK(!opens(with(p.section[Units] + 4, (uint16_t)kUnits)));        // next
  CHECK(!opens(with(p.section[Units] + 6, (uint8_t)0)));              // length
  CHECK(!opens(with(p.section[Units] + 8, (uint8_t)kKinds)));         // neighbours
  CHECK(!opens(with(p.section[Units] + 9, (uint8_t)kKinds)));
}

TEST(refuses_numbers_that_are_none) {
  const Pack p = makePack();
  for (int section : {RuleWeights, Levels, Codebooks, Pulse}) for (float x : {NAN, INFINITY}) {
    Bytes b = p.bytes;
    poke(b, p.section[section] + 8, x);
    CHECK(!opens(b));
  }
  for (float x : {-0.1f, 3.2f}) {  // no step between two frequencies
    Bytes b = p.bytes;
    poke(b, p.section[Codebooks] + 8, x);
    CHECK(!opens(b));
  }
}

TEST(refuses_wrong_maps_of_frames) {
  const Pack p = makePack("a", true);
  const size_t map = p.section[Frames] + 5 * unitBytes(true);  // of the last unit
  const auto with = [&](size_t at, int value) { Bytes b = p.bytes; b[at] = (uint8_t)value; return b; };
  CHECK(opens(p.bytes));
  CHECK(!opens(with(map, p.bytes[map] & ~1)));             // the first frame missing
  CHECK(!opens(with(map + 2, p.bytes[map + 2] & ~8)));     // the last one missing
  CHECK(!opens(with(map + 2, p.bytes[map + 2] | 16)));     // one behind the last
  CHECK(!opens(with(map + 1, 0xFF)));                      // more than there are
}

TEST(frames_left_out_are_on_the_line_between_the_others) {
  Voice whole(makePack().bytes), gaps(makePack("a", true).bytes);
  CHECK(gaps.opened);
  for (float speed : {0.3f, 0.7f, 1.f, 1.6f, 3.f}) {
    const auto x = speak(whole.get(), "s_ˈa_t s_a, a_t_a.", speed), y = speak(gaps.get(), "s_ˈa_t s_a, a_t_a.", speed);
    CHECK_EQ(x.size(), y.size());
    int most = 0;
    for (size_t i = 0; i < std::min(x.size(), y.size()); ++i) most = std::max(most, abs(x[i] - y[i]));
    CHECK(most <= 3);
  }
}

// Frequencies in a heap or beyond the highest one must not make the filter burst.
TEST(impossible_spectra_do_not_burst) {
  const double usual = level(speak(Voice(makePack().bytes).get(), "a_t_a_s.", 1, 0.01f));
  for (float step : {0.f, 0.25f, 3.f}) {
    Pack p = makePack();
    for (size_t i = 0; i < kOrder * 256; ++i) poke(p.bytes, p.section[Codebooks] + 4 * i, step);
    Voice voice(p.bytes);
    CHECK(voice.opened);
    const double now = level(speak(voice.get(), "a_t_a_s.", 1, 0.01f));
    CHECK(now < 30 * usual);
  }
}

// Whatever wren_init lets through must be safe to speak with; a sanitizer build tells.
TEST(damaged_packs_are_safe) {
  const Pack p = makePack("a", true);
  uint32_t random = 1;
  const auto next = [&] { random = random * 1664525u + 1013904223u; return random >> 8; };
  int spoke = 0;
  for (int i = 0; i < 400; ++i) {
    Bytes b = p.bytes;
    const size_t from = i % 2 ? p.section[Phones] : 0, to = i % 4 == 3 ? b.size() : p.section[Codebooks];
    if (i % 8 == 0) b[p.section[Frames] + next() % kUnits * unitBytes(true) + next() % kMapBytes] = (uint8_t)next();
    for (int k = i % 5; k >= 0; --k) b[from + next() % (to - from)] = (uint8_t)next();
    Voice voice(b);
    if (!voice.opened) continue;
    speak(voice.get(), "s_ˈa_t, t_a_s_a.");
    ++spoke;
  }
  CHECK(spoke > 50);
}
