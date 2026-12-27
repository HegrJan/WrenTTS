/* Opening a voice pack. Everything the synthesizer later follows without looking (offsets,
 * indices, links, numbers) is checked here, once. The frames themselves are not: they are megabytes. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

#define NUMBER_MAX 1000.0f /* far above any in a voice */

static const char PACK_MAGIC[4] = {'W', 'R', 'V', '3'};

typedef struct {
    const uint8_t *data;
    size_t size;
    const pack_head_t *head;
} image_t;

/* The section when count items of item_size bytes lie within the image, else NULL. */
static const void *section(const image_t *im, int which, uint64_t count, size_t item_size) {
    const uint32_t at = im->head->section[which];
    if (at % 4 || at < sizeof(pack_head_t) || at > im->size) return NULL;
    return count * item_size <= im->size - at ? im->data + at : NULL;
}

static bool all_within(const float *x, int count, float lo, float hi) {
    for (int i = 0; i < count; i++) if (!(x[i] >= lo && x[i] <= hi)) return false; /* for a NaN too */
    return true;
}

static bool phones_valid(const pack_t *p) {
    const phone_t *pause = &p->phones[0];
    if (pause->track != 0 || pause->release != NO_PHONE) return false;
    for (int i = 0; i < p->head->phones; i++) {
        const phone_t *b = &p->phones[i];
        if (b->track >= p->kinds || (b->release != NO_PHONE && b->release >= p->kinds)) return false;
    }
    return true;
}

static bool unit_index_valid(const pack_t *p) {
    for (int i = 0; i < p->kinds; i++) if (p->first_unit[i] > p->first_unit[i + 1]) return false;
    return p->first_unit[p->kinds] < NO_UNIT;
}

static int map_size(const unit_t *q) { return (q->len + 7) / 8; }

/* Its map lies within the frames and has the first and the last frame, and there are as many as it says. */
static bool unit_frames_valid(const pack_t *p, const unit_t *q) {
    const uint32_t bytes = p->head->frames;
    const int size = map_size(q), last = q->len - 1;
    if (!q->len || q->data > bytes || (uint32_t)size > bytes - q->data) return false;
    const uint8_t *map = p->frames + q->data;
    if (!(map[0] & 1) || map[last / 8] >> (last % 8) != 1) return false;
    uint32_t stored = 0;
    for (int i = 0; i < size; i++) stored += (uint32_t)__builtin_popcount(map[i]);
    return stored * p->frame_size <= bytes - q->data - (uint32_t)size;
}

/* Of a byte. The processor has no instruction for it, and the compiler's function is slower. */
static int bits_set(unsigned x) {
    x -= x >> 1 & 0x55;
    x = (x & 0x33) + (x >> 2 & 0x33);
    return (int)((x + (x >> 4)) & 0x0F);
}

walk_t walk_start(const pack_t *p, const unit_t *q) {
    const uint8_t *map = p->frames + q->data, *frame = map + map_size(q);
    return (walk_t){.map = map, .frame_size = p->frame_size, .a = frame, .b = frame};
}

spot_t unit_spot(const pack_t *p, const unit_t *q, int i) {
    const uint8_t *map = p->frames + q->data;
    int before = i, after = i, stored = 0; /* stored: how many before frame i */
    for (int k = 0; k < i / 8; k++) stored += bits_set(map[k]);
    stored += bits_set(map[i / 8] & ((1u << (i % 8)) - 1));
    const uint8_t *frame = map + map_size(q) + (uint32_t)stored * p->frame_size;
    if (map[i / 8] >> (i % 8) & 1) return (spot_t){frame, frame, 0};
    while (!(map[before / 8] >> (before % 8) & 1)) before--;
    while (!(map[after / 8] >> (after % 8) & 1)) after++;
    return (spot_t){frame - p->frame_size, frame, (float)(i - before) / (float)(after - before)};
}

static bool units_valid(const pack_t *p) {
    const int count = p->first_unit[p->kinds];
    for (int i = 0; i < count; i++) {
        const unit_t *q = &p->units[i];
        if (!unit_frames_valid(p, q)) return false;
        if (q->next != NO_UNIT && q->next >= count) return false;
        if (q->left >= p->kinds || q->right >= p->kinds) return false;
    }
    return true;
}

bool pack_open(pack_t *p, const void *data, size_t size) {
    memset(p, 0, sizeof *p);
    if (!data || (uintptr_t)data % 4 || size < sizeof(pack_head_t)) return false;
    const pack_head_t *h = data;
    const image_t im = {data, size, h};
    if (memcmp(h->magic, PACK_MAGIC, sizeof PACK_MAGIC)) return false;
    if (h->order < JOIN_DIM || h->order > ORDER_MAX || h->order % 2) return false;
    if (!h->phones || h->phones >= NO_PHONE || !h->tracks || h->tracks >= NO_PHONE) return false;
    if (!(h->pitch > 4 && h->pitch < 10)) return false; /* 16 Hz .. 1 kHz; false for a NaN too */
    for (int i = 0; i < 4; i++) if (!isfinite(h->bias[i])) return false;

    pack_t q = {.head = h, .order = h->order, .kinds = h->tracks, .frame_size = h->order + 3u};
    q.phones = section(&im, SEC_PHONES, h->phones, sizeof *q.phones);
    q.rule_keys = section(&im, SEC_RULE_KEYS, h->rules, sizeof *q.rule_keys);
    q.rule_weights = section(&im, SEC_RULE_WEIGHTS, h->rules, sizeof *q.rule_weights);
    q.first_unit = section(&im, SEC_FIRST_UNIT, h->tracks + 1u, sizeof *q.first_unit);
    q.likeness = section(&im, SEC_LIKENESS, (uint64_t)h->tracks * h->tracks, 1);
    q.levels = section(&im, SEC_LEVELS, h->tracks, sizeof *q.levels);
    const float (*codebooks)[256] = section(&im, SEC_CODEBOOKS, h->order, sizeof *codebooks);
    q.pulse = section(&im, SEC_PULSE, 2 * PULSE_LEN, sizeof *q.pulse);
    q.frames = section(&im, SEC_FRAMES, h->frames, 1);
    if (!q.phones || !q.rule_keys || !q.rule_weights || !q.first_unit || !q.likeness || !q.levels || !codebooks ||
        !q.pulse || !q.frames || !phones_valid(&q) || !unit_index_valid(&q)) return false;
    if (!all_within(q.rule_weights[0], h->rules * 4, -NUMBER_MAX, NUMBER_MAX) || !all_within(q.levels[0], q.kinds * 4, -NUMBER_MAX, NUMBER_MAX) ||
        !all_within(codebooks[0], q.order * 256, 0, WREN_PI) || !all_within(q.pulse, 2 * PULSE_LEN, -NUMBER_MAX, NUMBER_MAX)) return false;
    q.units = section(&im, SEC_UNITS, q.first_unit[q.kinds], sizeof *q.units);
    if (!q.units || !units_valid(&q)) return false;
    for (int c = 0; c < q.order; c++) q.codebook[c] = codebooks[c];
    *p = q;
    return true;
}
