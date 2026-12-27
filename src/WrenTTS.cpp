// SPDX-License-Identifier: GPL-3.0-or-later
#include "WrenTTS.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

#include "espeak-ng/espeak_ng.h"
#include "espeak-ng/speak_lib.h"
#include "espeak_data.h"

namespace {

constexpr const char* DATA_PATH = "/espeak";  // any name: the files are in flash (espk_vfs)
constexpr const char* PLAIN_VOICE = "gmw/en-US";
constexpr int NORMAL_WPM = 175;  // espeak-ng's own rate at speed 1
constexpr int WPM_MIN = 80, WPM_MAX = 450;
// espeak-ng hands over its samples in buffers of this length. Its first buffer is the first
// sound, so a short one starts the speech early.
constexpr int BUFFER_MS = 12;
constexpr size_t BLOCK_SAMPLES = 256;

struct EspeakVoice {
  const char* name;
  const char* file;
  int volume;  // makes them about equally loud; 100 is its own
};
constexpr EspeakVoice ESPEAK_VOICES[] = {
    {"Espeak", PLAIN_VOICE, 100}, {"Espeak male", "gmw/en-US+Gene", 65}, {"Espeak female", "gmw/en-US+f5", 100}};
constexpr size_t ESPEAK_VOICE_COUNT = sizeof(ESPEAK_VOICES) / sizeof(ESPEAK_VOICES[0]);

// Where the samples of espeak-ng go while it speaks.
WrenTTS::Sink s_sink = nullptr;
void* s_context = nullptr;

// espeak-ng calls this with every buffer, and with none at the end; non-zero stops it.
int onEspeak(short* wav, int count, espeak_EVENT*) {
  return !wav || count <= 0 || s_sink(s_context, wav, (size_t)count) ? 0 : 1;
}

wren_t* allocateEngine() {
#ifdef ESP_PLATFORM
  // Internal memory: PSRAM would be too slow.
  void* memory = heap_caps_aligned_alloc(alignof(double), wren_size(), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  void* memory = malloc(wren_size());
#endif
  return static_cast<wren_t*>(memory);
}

// The mark wren_start takes for the end of a clause that espeak-ng ended with this terminator.
char clauseMark(int terminator) {
  constexpr int SENTENCE = 0x80000;  // CLAUSE_TYPE_SENTENCE in translate.h of espeak-ng
  return terminator & SENTENCE ? '.' : ',';
}

// The most of ipa, up to max bytes, that ends between two words, or at least two phonemes.
size_t phonemesThatFit(const char* ipa, size_t max) {
  constexpr char GAPS[] = {' ', '_'};
  for (const char gap : GAPS) {
    for (size_t n = max; n > 0; --n) if (ipa[n] == gap) return n;
  }
  return 0;
}

}  // namespace

bool WrenTTS::fail(const char* problem) {
  problem_ = problem;
  return false;
}

bool WrenTTS::begin(const char* partition) { return started_ || start(voices_.openPartition(partition)); }

bool WrenTTS::begin(const void* image, size_t size) { return started_ || start(voices_.open(image, size)); }

// fault: why there are no measured voices, or nullptr.
bool WrenTTS::start(const char* fault) {
  espk_vfs_set(DATA_PATH, espeak_data_files, ESPEAK_DATA_FILES);
  espeak_ng_InitializePath(DATA_PATH);
  espeak_ng_STATUS status = espeak_ng_Initialize(nullptr);
  if (status == ENS_OK) status = espeak_ng_InitializeOutput(ENOUTPUT_MODE_SYNCHRONOUS, BUFFER_MS, nullptr);
  if (status != ENS_OK) return fail("espeak-ng did not start");
  espeak_SetSynthCallback(onEspeak);
  if (!useEspeakVoice(PLAIN_VOICE)) return false;
  started_ = true;
  setVoice(voiceName(0));
  problem_ = fault;
  return true;
}

size_t WrenTTS::voiceCount() const { return voices_.count() + ESPEAK_VOICE_COUNT; }

const char* WrenTTS::voiceName(size_t i) const {
  if (isMeasured(i)) return voices_.at(i).name;
  i -= voices_.count();
  return i < ESPEAK_VOICE_COUNT ? ESPEAK_VOICES[i].name : nullptr;
}

bool WrenTTS::setVoice(const char* name) {
  for (size_t i = 0; name && i < voiceCount(); ++i) {
    if (strcmp(voiceName(i), name) != 0) continue;
    voice_ = i;
    if (isMeasured(i)) setSpeaker(voices_.at(i).speaker);
    problem_ = nullptr;
    return true;
  }
  return fail("no such voice");
}

bool WrenTTS::speaker(wren_speaker_t& out) const {
  if (!isMeasured(voice_)) return false;
  out = speaker_;
  return true;
}

bool WrenTTS::setSpeaker(const wren_speaker_t& speaker) {
  if (!isMeasured(voice_)) return false;
  speaker_ = speaker;
  speakerChanged_ = true;
  return true;
}

bool WrenTTS::speak(const char* text, float speed, Sink sink, void* context) {
  problem_ = nullptr;
  if (!started_) return fail("begin() is missing");
  if (!text || !sink) return fail("nothing to speak, or nowhere to");
  if (!(speed > 0)) speed = 1;  // for a NaN too
  const Output out = {sink, context};
  return isMeasured(voice_) ? speakMeasured(text, speed, out) : speakEspeak(text, speed, out);
}

// Makes espeak-ng speak, or spell out in phonemes, as this voice.
bool WrenTTS::useEspeakVoice(const char* file) {
  if (espeakVoice_ && strcmp(espeakVoice_, file) == 0) return true;
  if (espeak_ng_SetVoiceByName(file) != ENS_OK) return fail("espeak-ng voice did not load");
  espeakVoice_ = file;
  return true;
}

bool WrenTTS::speakEspeak(const char* text, float speed, Output out) {
  const EspeakVoice& voice = ESPEAK_VOICES[voice_ - voices_.count()];
  if (!useEspeakVoice(voice.file)) return false;
  const float wpm = fminf(fmaxf(NORMAL_WPM * speed, WPM_MIN), WPM_MAX);
  espeak_ng_SetParameter(espeakRATE, (int)lrintf(wpm), 0);
  espeak_ng_SetParameter(espeakVOLUME, voice.volume, 0);
  s_sink = out.sink;
  s_context = out.context;
  espeak_ng_Synthesize(text, strlen(text) + 1, 0, POS_CHARACTER, 0, espeakCHARS_AUTO, nullptr, nullptr);
  return true;
}

// Opens the voice unless it is open already.
bool WrenTTS::openMeasured(const WrenVoice& voice) {
  if (!engine_) engine_ = allocateEngine();
  if (!engine_) return fail("no memory for a measured voice");
  if (tracks_ != voice.tracks) {
    tracks_ = nullptr;
    if (!wren_init(engine_, voice.tracks, voice.size)) return fail("damaged voice");
    tracks_ = voice.tracks;
    speakerChanged_ = true;
  }
  if (speakerChanged_) wren_set_speaker(engine_, &speaker_);
  speakerChanged_ = false;
  return true;
}

// Speaks the clauses together as far as their phonemes fit into phonemes_.
bool WrenTTS::speakMeasured(const char* text, float speed, Output out) {
  const WrenVoice voice = voices_.at(voice_);
  if (!useEspeakVoice(PLAIN_VOICE) || !openMeasured(voice)) return false;
  constexpr size_t MARK_SIZE = 2;  // a mark and a space behind each clause
  constexpr size_t ROOM = PHONEMES_SIZE - MARK_SIZE - 1;
  size_t used = 0;
  phonemes_[0] = '\0';
  const void* rest = text;
  while (rest) {
    const char* clause = static_cast<const char*>(rest);
    int terminator = 0;
    const char* ipa = espeak_TextToPhonemesWithTerminator(&rest, espeakCHARS_AUTO, espeakPHONEMES_IPA | ('_' << 8), &terminator);
    if (!ipa || rest == clause) break;  // espeak-ng failed, and would again
    if (!*ipa) continue;
    size_t length = strlen(ipa);
    if (used && length > ROOM - used) {
      if (!speakPhonemes(phonemes_, voice, speed, out)) return true;
      used = 0;
    }
    while (length > ROOM) {
      const size_t part = phonemesThatFit(ipa, ROOM);
      if (!part) break;
      memcpy(phonemes_, ipa, part);
      phonemes_[part] = '\0';
      if (!speakPhonemes(phonemes_, voice, speed, out)) return true;
      ipa += part;
      length -= part;
    }
    if (length > ROOM) continue;  // no phonemes: nothing espeak-ng makes
    memcpy(phonemes_ + used, ipa, length);
    used += length;
    phonemes_[used++] = clauseMark(terminator);
    phonemes_[used++] = ' ';
    phonemes_[used] = '\0';
  }
  if (used) speakPhonemes(phonemes_, voice, speed, out);
  return true;
}

// False when the sink stopped the speech.
bool WrenTTS::speakPhonemes(const char* ipa, const WrenVoice& voice, float speed, Output out) {
  int16_t block[BLOCK_SAMPLES];
  while (ipa && wren_start(engine_, ipa, voice.pace * speed, &ipa)) {
    while (const size_t count = wren_read(engine_, block, BLOCK_SAMPLES, voice.gain)) {
      if (!out.sink(out.context, block, count)) return false;
    }
  }
  return true;
}
