/* Timing and melody of the chosen units, blended with those of the rules. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

/* Share of the recordings' own against the rules' */
#define OWN_LENGTH 0.7f
#define OWN_PITCH 0.7f
#define LONG_RUN 5     /* states; a longer recorded stretch keeps half its distance to the rules */
#define SMOOTH_HALF 16 /* frames */
/* Up to this speed everything shortens alike. Beyond it the pauses give more, by this power of what
 * the sounds give: with speech recognisers fast speech was understood much better so. */
#define EVEN_SPEED 1.15f
#define PAUSE_GIVES 2.5f

void melody_filter(int16_t *y, int n, const float *weights, int half) {
    int16_t before[4]; /* the unsmoothed values in front of y[i] */
    const int16_t last = y[n - 1];
    for (int i = 0; i < half; i++) before[i] = y[0];
    for (int i = 0; i < n; i++) {
        const int16_t now = y[i];
        float sum = weights[half] * now;
        for (int k = 1; k <= half; k++) sum += weights[half - k] * before[half - k] + weights[half + k] * (i + k < n ? y[i + k] : last);
        for (int k = 0; k + 1 < half; k++) before[k] = before[k + 1];
        before[half - 1] = now;
        y[i] = (int16_t)lrintf(sum);
    }
}

/* The length of a state when all shorten alike */
static float even_length(const wren_t *v, const state_t *s, float speed) {
    const float rules = s->end - s->start;
    if (!s->kind) return rules;
    return expf((1 - OWN_LENGTH) * logf(fmaxf(rules, 1)) + OWN_LENGTH * logf(v->pack.units[s->unit].len / speed));
}

/* What the lengths of sounds and pauses are multiplied with; the whole takes as long as when all shorten alike. */
static void share_out(const wren_t *v, float speed, float *sounds, float *pauses) {
    const utterance_t *u = &v->u;
    *sounds = *pauses = 1;
    if (speed <= EVEN_SPEED) return;
    float sound = 0, pause = 0;
    for (int k = 0; k < u->states; k++) *(u->state[k].kind ? &sound : &pause) += even_length(v, &u->state[k], speed);
    const float fast = speed / EVEN_SPEED;
    float low = 0, high = 1; /* what the sounds give lies between them */
    for (int step = 0; step < 16; step++) {
        const float gives = (low + high) / 2;
        *sounds = fast * gives;
        *pauses = fast * powf(gives, PAUSE_GIVES);
        if (sound * *sounds + pause * *pauses < sound + pause) low = gives; else high = gives;
    }
}

/* New lengths of the states, and the rules' pitch moved along with them. */
static bool blend_lengths(wren_t *v, float speed) {
    utterance_t *u = &v->u;
    float at = 0;
    int done = 0;
    float sounds, pauses;
    share_out(v, speed, &sounds, &pauses);
    for (int k = 0; k < u->states; k++) {
        state_t *s = &u->state[k];
        const float old = s->end - s->start, len = even_length(v, s, speed) * (s->kind ? sounds : pauses);
        const int end = (int)ceilf(at + len);
        if (end + 2 > FRAMES_MAX) return false;
        for (; done < end; done++) {
            const float t = s->start + (done - at) / len * old;
            int j = (int)t;
            float f = t - j;
            if (j + 1 >= u->frames) { j = u->frames - 2; f = 1; }
            u->pitch[done] = (int16_t)(u->rule_pitch[j] + f * (u->rule_pitch[j + 1] - u->rule_pitch[j]));
        }
        s->start = at;
        at += len;
        s->end = at;
    }
    u->pitch[done] = u->pitch[done - 1];
    u->frames = done + 1;
    memcpy(u->rule_pitch, u->pitch, sizeof(u->pitch[0]) * u->frames);
    return true;
}

/* The recorded pitch at a frame of state s; false when unvoiced. Asked for frame after frame. */
static bool own_pitch(const wren_t *v, const state_t *s, walk_t *walk, int frame, float *pitch) {
    const unit_t *q = &v->pack.units[s->unit];
    const float len = fmaxf(s->end - s->start, 1);
    const int j = min_int((int)lrintf((frame - s->start) / len * (q->len - 1)), q->len - 1);
    const spot_t spot = walk_to(walk, j);
    const float stored = spot_pitch(&v->pack, &spot);
    if (!(stored > 0)) return false;
    *pitch = stored_pitch(stored) * PITCH_ONE;
    return true;
}

/* How far a run of states from one recording is moved towards the melody of the rules.
 * False when it has too little voice to have a melody. */
static bool run_shift(const wren_t *v, int first, int end, float *shift) {
    const utterance_t *u = &v->u;
    float own = 0, rules = 0, pitch;
    int n = 0;
    for (int k = first; k < end; k++) {
        const state_t *s = &u->state[k];
        walk_t walk = walk_start(&v->pack, &v->pack.units[s->unit]);
        for (int i = (int)ceilf(s->start); i < s->end && i < u->frames; i++) {
            if (!own_pitch(v, s, &walk, i, &pitch)) continue;
            own += pitch;
            rules += u->rule_pitch[i];
            n++;
        }
    }
    if (n < 2) return false;
    *shift = (rules - own) / n * (end - first > LONG_RUN ? 0.5f : 1.0f);
    return true;
}

bool melody_blend(wren_t *v, float speed) {
    utterance_t *u = &v->u;
    if (!blend_lengths(v, speed)) return false;

    /* The recorded pitch where voiced, straight lines in between */
    int last = -1; /* the latest voiced frame */
    for (int k = 0; k < u->states;) {
        if (!u->state[k].kind) { k++; continue; }
        int end = k + 1;
        while (end < u->states && u->state[end].kind && v->pack.units[u->state[end - 1].unit].next == u->state[end].unit) end++;
        float shift, pitch;
        if (!run_shift(v, k, end, &shift)) { k = end; continue; }
        for (; k < end; k++) {
            const state_t *s = &u->state[k];
            walk_t walk = walk_start(&v->pack, &v->pack.units[s->unit]);
            for (int i = (int)ceilf(s->start); i < s->end && i < u->frames; i++) {
                if (!own_pitch(v, s, &walk, i, &pitch)) continue;
                pitch += shift;
                for (int g = last + 1; g < i; g++) u->pitch[g] = to_pitch(last < 0 ? pitch : u->pitch[last] + (pitch - u->pitch[last]) * (g - last) / (i - last));
                u->pitch[i] = to_pitch(pitch);
                last = i;
            }
        }
    }
    if (last < 0) return true; /* all unvoiced: the rules' */
    for (int g = last + 1; g < u->frames; g++) u->pitch[g] = u->pitch[last];
    static const float WINDOW[7] = {0.0366117f, 0.125f, 0.2133883f, 0.25f, 0.2133883f, 0.125f, 0.0366117f};
    melody_filter(u->pitch, u->frames, WINDOW, 3);
    for (int i = 0; i < u->frames; i++) u->pitch[i] = (int16_t)((1 - OWN_PITCH) * u->rule_pitch[i] + OWN_PITCH * u->pitch[i]);
    return true;
}

/* The melodies of the units, joined as they are, sound like trembling. */
void melody_smooth(wren_t *v) {
    utterance_t *u = &v->u;
    const float centre = v->pack.head->pitch * PITCH_ONE;
    float window[SMOOTH_HALF + 1];
    for (int i = 0; i <= SMOOTH_HALF; i++) window[i] = 0.5f + 0.5f * cosf(WREN_PI * i / (SMOOTH_HALF + 1));
    int16_t *out = u->rule_pitch; /* not needed any more */
    for (int k = 0; k < u->states;) {
        if (!u->state[k].kind) { k++; continue; }
        int end = k;
        while (end < u->states && u->state[end].kind) end++;
        const int a = (int)ceilf(u->state[k].start), z = min_int((int)ceilf(u->state[end - 1].end), u->frames);
        for (int i = a; i < z; i++) {
            float sum = 0, weight = 0;
            for (int j = i - SMOOTH_HALF < a ? a : i - SMOOTH_HALF; j <= i + SMOOTH_HALF && j < z; j++) {
                const float w = window[j < i ? i - j : j - i];
                sum += w * u->pitch[j];
                weight += w;
            }
            out[i] = to_pitch(centre + (sum / weight - centre) * v->speaker.expr + v->speaker.semis * (PITCH_ONE / 12));
        }
        if (z > a) memcpy(u->pitch + a, out + a, sizeof(out[0]) * (size_t)(z - a));
        k = end;
    }
}
