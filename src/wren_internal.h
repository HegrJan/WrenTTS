/* What the parts of the engine share. Times are in frames of WREN_HOP samples (5 ms) unless
 * they say otherwise; pitch is log2(Hz) * PITCH_ONE in an int16. */
#ifndef WREN_INTERNAL_H
#define WREN_INTERNAL_H

/* Arduino builds for size; here speed matters more. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

#include "wren_engine.h"

#define WREN_HOP 110         /* samples per frame of the tracks */
#define WARP_MIN 0.8f
#define WARP_MAX 1.25f
#define HOP_MAX 138        /* samples per frame at WARP_MAX, even */
#define ORDER_MAX 40       /* line spectral frequencies per frame */
#define JOIN_DIM 16        /* of them compared at a join; the least order of a pack */
#define PHONES_MAX 176     /* phonemes and pauses of an utterance */
#define STATES_MAX (PHONES_MAX * 2)
#define FRAMES_MAX 2800
#define CANDIDATES 12      /* tracks per state that stay in the running */
#define JOIN_CACHE 8       /* a power of two */
#define EXCITATION_LEN 1024 /* ring of source samples, a power of two */
#define PULSE_LEN 512
#define PULSE_CENTRE 256
#define LSF_CACHE 4        /* a power of two */
#define SINC_LEN 8         /* taps of the rate conversion, a power of two */
#define SINC_PHASES 64     /* and its positions between two samples */
#define PITCH_ONE 2048.0f
#define NO_UNIT 0xFFFF
#define NO_PHONE 0xFF
#define NO_FRAME 0xFFFFFFFFu
#define SILENCE_DB (-95.0f)
#define DB_TO_NEPER 0.115129255f
#define WREN_PI 3.14159265f

/* ---- the pack as it lies in flash: little-endian, written by pack.py ---- */
enum {
    SEC_PHONES, SEC_RULE_KEYS, SEC_RULE_WEIGHTS, SEC_FIRST_UNIT, SEC_UNITS, SEC_LIKENESS,
    SEC_LEVELS, SEC_CODEBOOKS, SEC_PULSE, SEC_FRAMES, SEC_COUNT = 16
};
typedef struct {
    char magic[4];
    uint16_t order, phones, tracks, rules; /* tracks: kinds of track; a stop has two */
    uint32_t frames; /* bytes of the frames and their maps */
    float breath; /* not used by this version */
    float pitch;  /* the speaker's usual log2(Hz) */
    float bias[4];
    uint32_t section[SEC_COUNT];
} pack_head_t;
typedef struct {
    char name[10]; /* IPA; closed by a 0 when shorter */
    uint8_t cls, vowel;
    uint8_t track, release;    /* kinds of track: of the sound or its closure, and of the release */
    uint8_t release_len;
    uint8_t sharp;             /* not 0: its burst begins at once, instead of swelling */
} phone_t;
typedef struct {
    uint32_t data; /* where in the frames it lies: a map with a bit for each of its frames, 1 when the
                    * frame is stored, then these. Others lie on a line between the stored ones around
                    * them; the first and the last are always there. */
    uint16_t next; /* the unit that followed in the recording, or NO_UNIT */
    uint8_t len;
    uint8_t flags; /* UNIT_*, and from UNIT_ROUGH_SHIFT up how unsteady it is */
    uint8_t left, right; /* its neighbours in the recording */
    uint8_t pitch, level;
} unit_t;
#define UNIT_STRESSED 1
#define UNIT_FINAL 2
#define UNIT_ROUGH_SHIFT 2
_Static_assert(sizeof(pack_head_t) == 104 && sizeof(phone_t) == 16 && sizeof(unit_t) == 12, "layout of a voice pack");

typedef struct {
    const pack_head_t *head;
    const phone_t *phones;       /* 0 is the pause */
    const uint32_t *rule_keys;   /* ascending */
    const float (*rule_weights)[4];
    const uint16_t *first_unit;  /* of each kind of track, and the end */
    const unit_t *units;
    const uint8_t *likeness;     /* kinds x kinds: 0 the same .. 100 */
    const float (*levels)[4];    /* usual level of a kind: [stressed * 2 + final] */
    const float *codebook[ORDER_MAX]; /* 256 steps for each frequency, 0..pi */
    const float *pulse;          /* PULSE_LEN lows, PULSE_LEN highs */
    const uint8_t *frames;       /* a stored one: order LSF steps, level, pitch, noise */
    uint32_t frame_size;
    int order, kinds;
} pack_t;

/* A sound, or half of a stop. */
typedef enum { PART_WHOLE, PART_CLOSURE, PART_RELEASE } part_t;
typedef struct {
    float start, end;
    uint16_t unit;
    uint8_t kind, stress; /* kind 0 is a pause */
    uint8_t part;
    bool sharp; /* a release whose burst begins at once */
} state_t;

typedef struct {
    int phones;
    uint8_t phone[PHONES_MAX], stress[PHONES_MAX];
    bool word_end[PHONES_MAX];
    float pause[PHONES_MAX]; /* length of a pause */
    int states, frames;
    state_t state[STATES_MAX];
    uint16_t candidate[STATES_MAX][CANDIDATES];
    uint8_t back[STATES_MAX][CANDIDATES];
    int16_t rule_pitch[FRAMES_MAX], pitch[FRAMES_MAX];
} utterance_t;

/* A second-order section in each of the two halves of the filter. */
typedef struct {
    float coef[2], step[2];
    float tap[2][2]; /* its partial sums at the last two samples: [sample % 2][half] */
} section_t;

typedef struct {
    int state;       /* of the latest frame */
    float level;     /* of the latest frame, dB */
    int join_frame[JOIN_CACHE];
    float join_step[JOIN_CACHE][ORDER_MAX + 1];
    /* frames of the pack, decoded: unit * 256 + frame of the unit */
    uint32_t cached_frame[LSF_CACHE];
    float cached_lsf[LSF_CACHE][ORDER_MAX];
    /* the two frames the filter glides between */
    float lsf[2][ORDER_MAX], gain[2];
    /* source */
    float excitation[EXCITATION_LEN];
    double pulse_time;
    float breath_lp[2], thin_lp[4];
    uint32_t random;
    /* filter */
    int sample;      /* the next one to make */
    uint8_t order[ORDER_MAX / 2]; /* which pair of frequencies each section has */
    section_t section[ORDER_MAX / 2];
    float last_tap[2][2], y[2];   /* behind the last section, and the output: [sample % 2] */
    float amp, amp_step;
    float deemph, highpass_in, highpass;
    /* made, but not read yet: half a frame at the voice's own rate */
    float block[HOP_MAX / 2];
    int block_at, block_len;
    /* rate conversion */
    float sinc_in[2 * SINC_LEN], sinc_pos;
    int sinc_at;
} render_t;

struct wren {
    pack_t pack;
    /* Kept in RAM, because the choice of the units needs them thousands of times per utterance */
    float join_codebook[JOIN_DIM][256];
    float log_len[256]; /* of a unit's length */
    wren_speaker_t speaker;
    /* made from the speaker */
    int hop;           /* samples per frame at the voice's own rate */
    float tilt;        /* of the de-emphasis */
    float breath_keep; /* share of the pulse in the highs that breath leaves */
    float sinc[SINC_PHASES + 1][SINC_LEN]; /* weights of the rate conversion */
    utterance_t u;
    render_t r;
};

/* ---- helpers ---- */
static inline int min_int(int a, int b) { return a < b ? a : b; }
static inline float clamp_float(float x, float lo, float hi) { return x > lo ? (x < hi ? x : hi) : lo; } /* lo for a NaN */
static inline int16_t to_pitch(float x) { return (int16_t)clamp_float(x, -32768, 32767); }

/* A frame of a unit: the share f of the way from one stored frame to another, or a itself when f is 0. */
typedef struct {
    const uint8_t *a, *b;
    float f;
} spot_t;
static inline float spot_byte(const spot_t *s, int at) { return s->f > 0 ? s->a[at] + s->f * (s->b[at] - s->a[at]) : s->a[at]; }
static inline float spot_level(const pack_t *p, const spot_t *s) { return spot_byte(s, p->order) * 0.4f - 100; }
static inline float spot_noise(const pack_t *p, const spot_t *s) { return spot_byte(s, p->order + 2) * (1.0f / 255); }
/* As stored_pitch takes it; 0 when unvoiced. */
static inline float spot_pitch(const pack_t *p, const spot_t *s) {
    const int at = p->order + 1;
    if (s->a[at] && s->b[at]) return spot_byte(s, at);
    return s->f < 0.5f ? s->a[at] : s->b[at];
}
static inline float unit_level(const unit_t *q) { return q->level * 0.4f; }
/* log2(Hz) of a stored pitch, which is not 0 */
static inline float stored_pitch(float f) { return f / 90.0f + 5.5f; }
/* The first n line spectral frequencies of a frame: stored as steps from one to the next. */
static inline void spot_lsf(const pack_t *p, const spot_t *s, float *lsf, int n) {
    float sum = 0;
    if (s->f > 0) for (int c = 0; c < n; c++) lsf[c] = sum += (1 - s->f) * p->codebook[c][s->a[c]] + s->f * p->codebook[c][s->b[c]];
    else for (int c = 0; c < n; c++) lsf[c] = sum += p->codebook[c][s->a[c]];
}

/* ---- wren_pack.c ---- */
bool pack_open(pack_t *p, const void *data, size_t size);
/* Frame i of a unit, 0 to its length - 1 */
spot_t unit_spot(const pack_t *p, const unit_t *q, int i);
/* The same for frame after frame, which is faster: a walk through a unit, from its first frame on. */
typedef struct {
    const uint8_t *map;
    uint32_t frame_size;
    const uint8_t *a, *b; /* two stored frames, one after the other, */
    int before, after;    /* and which frames of the unit they are */
} walk_t;
walk_t walk_start(const pack_t *p, const unit_t *q);
/* Frame i, never one before that of the last call */
static inline spot_t walk_to(walk_t *w, int i) {
    while (w->after < i) {
        w->before = w->after;
        w->a = w->b;
        do w->after++; while (!(w->map[w->after / 8] >> (w->after % 8) & 1));
        w->b += w->frame_size;
    }
    if (i == w->after) return (spot_t){w->b, w->b, 0};
    return (spot_t){w->a, w->b, (float)(i - w->before) / (float)(w->after - w->before)};
}

/* ---- wren_prosody.c ---- */
/* Reads up to max_phones; what is left, from a word's end on, goes to rest. False when nothing is to be said. */
bool prosody_parse(wren_t *v, const char *ipa, float speed, int max_phones, const char **rest);
/* States with their lengths, and the melody by rule. Returns the phonemes that found room. */
int prosody_plan(wren_t *v, float speed);

/* ---- wren_select.c ---- */
bool state_is_final(const utterance_t *u, int k);
/* The usual level of a sound like state k. */
float state_usual_level(const wren_t *v, int k);
/* Gives every state but the pauses its unit. */
void select_units(wren_t *v);

/* ---- wren_melody.c ---- */
/* Blends timing and melody of the units with those of the rules. False when it got too long. */
bool melody_blend(wren_t *v, float speed);
/* One calm line per phrase, with the speaker's pitch and liveliness. */
void melody_smooth(wren_t *v);
/* In-place weighted mean over 2 * half + 1 frames (half up to 4), ends held. */
void melody_filter(int16_t *y, int n, const float *weights, int half);

/* ---- wren_frames.c ---- */
int state_at_frame(const utterance_t *u, int frame, int from);
/* Spectrum and level (dB) of a frame, joins spread and phrases faded. */
void frame_make(wren_t *v, int frame, float *lsf, float *level);
/* Share of noise in the highs of a voiced frame; negative when it is unvoiced. */
float frame_noise_share(const wren_t *v, int frame, int state);

/* ---- wren_render.c ---- */
void render_start(wren_t *v);

#endif
