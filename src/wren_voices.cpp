// SPDX-License-Identifier: GPL-3.0-or-later
#include "wren_voices.h"

#include <math.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include <esp_partition.h>
#endif

namespace {

// The image as make_voices.py writes it: head, voice table, the tracks, and the magic again.
struct Head {
  char magic[4];
  uint16_t version, count;
  uint32_t size;      // of the whole image, the closing magic included
  uint32_t tableCrc;  // of the voice table
  uint32_t dataCrc;   // of the rest; checking megabytes would hold up the start, so only tools do
  uint32_t reserved[3];
};
static_assert(sizeof(Head) == 32, "layout of WrenTTS.bin");

struct Entry {
  char name[16];          // closed by a 0
  uint32_t offset, size;  // its tracks within the image
  float pace, gain, warp, semis, expr, breath, bright;
  uint32_t reserved[3];
};
static_assert(sizeof(Entry) == 64, "layout of WrenTTS.bin");

constexpr char MAGIC[] = "WREN";
constexpr size_t MAGIC_LEN = 4;
constexpr uint16_t VERSION = 2;

const Entry* table(const uint8_t* image) { return reinterpret_cast<const Entry*>(image + sizeof(Head)); }

uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = ~0u;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0);
  }
  return ~crc;
}

bool entryValid(const Entry& e, size_t dataStart, size_t dataEnd) {
  return e.name[0] && memchr(e.name, 0, sizeof(e.name)) && e.offset % 4 == 0 && e.offset >= dataStart &&
         e.offset <= dataEnd && e.size <= dataEnd - e.offset && isfinite(e.pace) && e.pace > 0 && isfinite(e.gain);
}

// What the head alone tells: nullptr when an image of head.size bytes may follow.
const char* headFault(const Head& head, size_t available) {
  if (memcmp(head.magic, MAGIC, MAGIC_LEN) != 0) return "no voice image";
  if (head.version != VERSION) return "voice image of another version";
  if (head.size > available || head.size < sizeof(Head) + head.count * sizeof(Entry) + MAGIC_LEN) return "voice image has a wrong size";
  return nullptr;
}

}  // namespace

const char* WrenVoices::open(const void* image, size_t size) {
  image_ = nullptr;
  count_ = 0;
  if (!image || reinterpret_cast<uintptr_t>(image) % 4 || size < sizeof(Head)) return "no voice image";
  const Head& head = *static_cast<const Head*>(image);
  if (const char* fault = headFault(head, size)) return fault;
  const uint8_t* bytes = static_cast<const uint8_t*>(image);
  // The closing magic is missing after an interrupted flashing.
  const size_t dataEnd = head.size - MAGIC_LEN;
  if (memcmp(bytes + dataEnd, MAGIC, MAGIC_LEN) != 0) return "voice image not written to its end";
  const size_t tableSize = head.count * sizeof(Entry);
  if (crc32(bytes + sizeof(Head), tableSize) != head.tableCrc) return "damaged voice table";
  for (size_t i = 0; i < head.count; ++i) {
    if (!entryValid(table(bytes)[i], sizeof(Head) + tableSize, dataEnd)) return "damaged voice table";
  }
  image_ = bytes;
  count_ = head.count;
  return nullptr;
}

const char* WrenVoices::openPartition(const char* name) {
#ifdef ESP_PLATFORM
  image_ = nullptr;
  count_ = 0;
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, name);
  if (!part) return "no voice partition";
  Head head;
  if (esp_partition_read(part, 0, &head, sizeof(head)) != ESP_OK) return "voice partition cannot be read";
  if (const char* fault = headFault(head, part->size)) return fault;
  const void* mapped = nullptr;
  esp_partition_mmap_handle_t handle;
  if (esp_partition_mmap(part, 0, head.size, ESP_PARTITION_MMAP_DATA, &mapped, &handle) != ESP_OK) return "voice partition cannot be mapped";
  // Mapped for good, unless it is damaged.
  const char* fault = open(mapped, head.size);
  if (fault) esp_partition_munmap(handle);
  return fault;
#else
  (void)name;
  return "no voice partition";
#endif
}

WrenVoice WrenVoices::at(size_t i) const {
  const Entry& e = table(image_)[i];
  return {e.name, image_ + e.offset, e.size, {e.warp, e.semis, e.expr, e.breath, e.bright}, e.pace, e.gain};
}
