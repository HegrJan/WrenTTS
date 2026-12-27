/* From phonemes to timing and melody. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

/* Pauses, in frames at speed 1 */
#define LEAD_PAUSE 6
#define END_PAUSE 24
#define COMMA_PAUSE 32
#define STOP_PAUSE 64

#define PHONE_LEN_MAX 400 /* frames; keeps a damaged rule from filling the utterance */

/* ---- phonemes ---- */

/* The stress mark at s (2 main, 1 secondary), or 0. Both are two bytes long. */
static int stress_mark(const char *s, size_t len) {
    if (len < 2 || (uint8_t)s[0] != 0xCB) return 0;
    return (uint8_t)s[1] == 0x88 ? 2 : (uint8_t)s[1] == 0x8C ? 1 : 0;
}

static int name_length(const phone_t *p) {
    const char *end = memchr(p->name, 0, sizeof p->name);
    return end ? (int)(end - p->name) : (int)sizeof p->name;
}

/* The phoneme called s, else the one whose name begins most like it; -1 when not even the
 * first letter fits. */
static int find_phone(const pack_t *p, const char *s, size_t len, int *stress) {
    char name[24];
    int n = 0;
    *stress = 0;
    for (size_t i = 0; i < len;) {
        const int mark = stress_mark(s + i, len - i);
        if (mark) { *stress = mark; i += 2; continue; }
        if (n < (int)sizeof name) name[n++] = s[i];
        i++;
    }
    if (!n) return -1;
    const int letter = (uint8_t)name[0] < 0x80 ? 1 : 2; /* bytes */
    int best = -1, best_score = -1;
    for (int i = 1; i < p->head->phones; i++) {
        const char *q = p->phones[i].name;
        const int l = name_length(&p->phones[i]);
        if (l == n && !memcmp(q, name, (size_t)n)) return i;
        int same = 0;
        while (same < l && same < n && q[same] == name[same]) same++;
        if (same >= letter && same * 16 - l > best_score) { best_score = same * 16 - l; best = i; }
    }
    return best;
}

static void add_phone(utterance_t *u, int phone, int stress, float pause) {
    const int i = u->phones++;
    u->phone[i] = (uint8_t)phone;
    u->stress[i] = (uint8_t)stress;
    u->word_end[i] = !phone;
    u->pause[i] = pause;
}

bool prosody_parse(wren_t *v, const char *ipa, float speed, int max_phones, const char **rest) {
    utterance_t *u = &v->u;
    const int room = max_phones - 1; /* one is kept for the pause at the end */
    int whole_phones = 0;            /* up to the last end of a word, and the text after it */
    const char *whole_end = NULL;
    float pause = 0;
    *rest = NULL;
    u->phones = 0;
    add_phone(u, 0, 0, LEAD_PAUSE);
    for (const char *s = ipa; *s;) {
        if (strchr(" _\n", *s)) { s++; continue; }
        if (strchr("|,.", *s)) {
            if (*s == '.') pause = STOP_PAUSE;
            else if (!pause) pause = COMMA_PAUSE;
            s++;
            continue;
        }
        const char *end = s + strcspn(s, " _|,.\n");
        int stress;
        const int phone = find_phone(&v->pack, s, (size_t)(end - s), &stress);
        const bool pausing = pause && u->phones > 1;
        if (u->phones + pausing + (phone > 0) > room) {
            /* A single word longer than an utterance is cut where it is. */
            *rest = whole_end ? whole_end : s;
            if (whole_end) u->phones = whole_phones;
            break;
        }
        if (pausing) add_phone(u, 0, 0, pause / speed);
        pause = 0;
        if (phone > 0) add_phone(u, phone, stress, 0);
        if (*end != '_' && u->phones > 1) {
            u->word_end[u->phones - 1] = true;
            whole_phones = u->phones;
            whole_end = end;
        }
        s = end;
    }
    if (u->phones < 2) { *rest = NULL; return false; }
    if (u->phone[u->phones - 1]) add_phone(u, 0, 0, END_PAUSE);
    return true;
}

/* ---- timing and pitch by rule: every rule that applies adds its weights ---- */

/* The kinds of rule, in the order pack.py numbers them */
enum {
    RULE_PHONE, RULE_PHONE_STRESS, RULE_STRESS, RULE_NEXT_VOWEL, RULE_LEFT, RULE_RIGHT, RULE_CLASS_LEFT,
    RULE_CLASS_RIGHT, RULE_WORD_START, RULE_WORD_END, RULE_WORD_BOTH, RULE_VOWELS_AFTER, RULE_VOWELS_BEFORE,
    RULE_END, RULE_END_PHONE, RULE_BEFORE_PAUSE, RULE_STRESSED_AFTER, RULE_STRESSED_BEFORE, RULE_STRESSED_BOTH,
    RULE_PHRASE_LENGTH, RULE_STRESS_AFTER, RULE_NEXT_VOWEL_AFTER
};
enum { ANY_VOWEL = 200, ANY_CONSONANT = 201 }; /* as a class in a rule */
#define VOWEL_CLASS 1

static void add_rule(const pack_t *p, float *sum, int rule, int a, int b, int c) {
    const uint32_t key = ((uint32_t)rule << 24) | ((uint32_t)a << 16) | ((uint32_t)b << 8) | (uint32_t)c;
    int lo = 0, hi = p->head->rules - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (p->rule_keys[mid] == key) {
            for (int i = 0; i < 4; i++) sum[i] += p->rule_weights[mid][i];
            return;
        }
        if (p->rule_keys[mid] < key) lo = mid + 1;
        else hi = mid - 1;
    }
}

/* out: log of the length in seconds, then the pitch at 20, 50 and 80 % (octaves from the speaker's usual) */
static void apply_rules(const wren_t *v, int i, float out[4]) {
    const pack_t *p = &v->pack;
    const utterance_t *u = &v->u;
    const uint8_t *phone = u->phone;
    const int n = u->phones;
    memcpy(out, p->head->bias, sizeof p->head->bias);

    /* the phrase around it, and the vowels and stresses on either side */
    int first = i, last = i;
    while (first > 0 && phone[first - 1]) first--;
    while (last + 1 < n && phone[last + 1]) last++;
    int before = 0, after = 0, stressed_before = 0, stressed_after = 0, next_vowel = -1;
    for (int j = first; j <= last; j++) {
        if (!p->phones[phone[j]].vowel) continue;
        const bool stressed = u->stress[j] == 2;
        if (j <= i) before++;
        if (j >= i) {
            if (!after) next_vowel = u->stress[j];
            after++;
        }
        if (j < i && stressed) stressed_before++;
        if (j > i && stressed) stressed_after++;
    }
    bool last_phrase = true;
    for (int j = last + 2; j < n; j++) if (phone[j]) last_phrase = false;

    const phone_t *b = &p->phones[phone[i]];
    const int stress = u->stress[i], cls = b->cls, sort = b->vowel ? ANY_VOWEL : ANY_CONSONANT;
    const int phrase = 1 + last_phrase;
    const int left = i ? p->phones[phone[i - 1]].cls : 0, right = i + 1 < n ? p->phones[phone[i + 1]].cls : 0;
    const int left_sort = left == VOWEL_CLASS ? ANY_VOWEL : left, right_sort = right == VOWEL_CLASS ? ANY_VOWEL : right;
    const int word_start = 1 + (i == 0 || u->word_end[i - 1] || !phone[i - 1]);
    const bool before_pause = i + 1 < n && !phone[i + 1];
    const int word_end = 1 + (u->word_end[i] || before_pause);

    add_rule(p, out, RULE_PHONE, phone[i], 0, 0);
    add_rule(p, out, RULE_PHONE_STRESS, phone[i], 1 + (stress > 0), 0);
    add_rule(p, out, RULE_STRESS, sort, stress + 1, 0);
    add_rule(p, out, RULE_NEXT_VOWEL, sort, next_vowel + 1, 0);
    add_rule(p, out, RULE_LEFT, sort, left_sort, 0);
    add_rule(p, out, RULE_RIGHT, sort, right_sort, 0);
    add_rule(p, out, RULE_CLASS_LEFT, cls, left, 0);
    add_rule(p, out, RULE_CLASS_RIGHT, cls, right, 0);
    add_rule(p, out, RULE_WORD_START, cls, word_start, 0);
    add_rule(p, out, RULE_WORD_END, cls, word_end, 0);
    add_rule(p, out, RULE_WORD_BOTH, sort, word_start, word_end);
    add_rule(p, out, RULE_VOWELS_AFTER, sort, min_int(after, 4) + 1, 0);
    add_rule(p, out, RULE_VOWELS_BEFORE, sort, min_int(before, 4) + 1, 0);
    add_rule(p, out, RULE_END, cls, min_int(after, 2) + 1, phrase);
    add_rule(p, out, RULE_END_PHONE, phone[i], 1 + (after <= 1), 0);
    add_rule(p, out, RULE_BEFORE_PAUSE, sort, 1 + before_pause, stress + 1);
    add_rule(p, out, RULE_STRESSED_AFTER, sort, min_int(stressed_after, 3) + 1, stress + 1);
    add_rule(p, out, RULE_STRESSED_BEFORE, sort, min_int(stressed_before, 3) + 1, stress + 1);
    add_rule(p, out, RULE_STRESSED_BOTH, min_int(stressed_before, 3) + 1, min_int(stressed_after, 3) + 1, phrase);
    add_rule(p, out, RULE_PHRASE_LENGTH, sort, min_int((last - first + 1) / 6, 5) + 1, 0);
    add_rule(p, out, RULE_STRESS_AFTER, stress + 1, min_int(after, 3) + 1, phrase);
    add_rule(p, out, RULE_NEXT_VOWEL_AFTER, next_vowel + 1, min_int(after, 3) + 1, phrase);
}

/* The melody while it is planned: straight lines from point to point, in 1/100 semitone. */
typedef struct {
    int16_t *out;
    int at;
    float value;
    bool any;
} line_t;

static void line_to(line_t *l, int x, float y) {
    if (!l->any) {
        for (int j = 0; j <= x; j++) l->out[j] = to_pitch(y * 100);
        l->any = true;
    } else {
        for (int j = l->at + 1; j <= x; j++) l->out[j] = to_pitch((l->value + (y - l->value) * (j - l->at) / (x - l->at)) * 100);
    }
    l->at = x;
    l->value = y;
}

static void add_state(utterance_t *u, int kind, int stress, float start, float end, part_t part, bool sharp) {
    u->state[u->states++] = (state_t){.start = start, .end = end, .unit = NO_UNIT, .kind = (uint8_t)kind, .stress = (uint8_t)stress, .part = part, .sharp = sharp};
}

int prosody_plan(wren_t *v, float speed) {
    utterance_t *u = &v->u;
    line_t line = {u->rule_pitch, 0, 0, false};
    int at = 0;
    u->states = 0;
    for (int i = 0; i < u->phones; i++) {
        const phone_t *b = &v->pack.phones[u->phone[i]];
        float out[4] = {0}, len = u->pause[i];
        if (u->phone[i]) {
            apply_rules(v, i, out);
            len = expf(out[0]) / speed * WREN_SAMPLE_RATE / WREN_HOP;
        }
        const int frames = (int)lrintf(clamp_float(len, 1, PHONE_LEN_MAX));
        if (at + frames + 2 > FRAMES_MAX) return i;
        if (u->phone[i]) for (int q = 0; q < 3; q++) line_to(&line, at + (int)lrintf((0.2f + 0.3f * q) * frames), out[1 + q] * 12);

        const float start = at, end = at + frames;
        if (b->release != NO_PHONE) {
            const float release = b->release_len < 0.6f * frames ? b->release_len : 0.6f * frames;
            add_state(u, b->track, u->stress[i], start, end - release, PART_CLOSURE, false);
            add_state(u, b->release, u->stress[i], end - release, end, PART_RELEASE, b->sharp);
        } else {
            add_state(u, b->track, u->stress[i], start, end, PART_WHOLE, false);
        }
        at += frames;
    }
    for (int j = line.at + 1; j <= at; j++) u->rule_pitch[j] = to_pitch(line.value * 100);
    u->frames = at + 1;

    /* Deep falls sound like creaking: below -5 semitones the line goes down slower. */
    for (int j = 0; j < u->frames; j++) {
        float y = u->rule_pitch[j] / 100.0f;
        if (y < -5) y = -5 + (y + 5) * 0.4f;
        u->rule_pitch[j] = (int16_t)lrintf(clamp_float((v->pack.head->pitch + y / 12) * PITCH_ONE, 0, 32767));
    }
    static const float WINDOW[9] = {0.0190983f, 0.0690983f, 0.1309017f, 0.1809017f, 0.2f, 0.1809017f, 0.1309017f, 0.0690983f, 0.0190983f};
    melody_filter(u->rule_pitch, u->frames, WINDOW, 4);
    return u->phones;
}
