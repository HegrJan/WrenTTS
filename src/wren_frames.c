/* The spectrum and level of each 5 ms frame, from the chosen units. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

#define JOIN_SPREAD 4        /* frames either side over which the step at a join is spread */
#define JOIN_STEP_MAX 14     /* dB; more is a real edge, a closure or a burst */
#define LEVEL_CORRECTION 0.3f /* share by which a unit is moved to the usual level of its sound */
#define LEVEL_OFF_MAX 8
#define PAUSE_LEVEL (-45.0f)  /* dB a pause starts from at most, */
#define PAUSE_FALL 2.5f       /* and falls by per frame */
/* Least distances of neighbouring line spectral frequencies, rad */
#define LSF_GAP 0.006f
#define LSF_GAP_MIN 0.003f
#define LSF_MIN 0.01f
#define LSF_TOP_MIN 2.0f /* of the highest one */

static int first_frame(const state_t *s) { return (int)ceilf(s->start); }
static int end_frame(const state_t *s) { return (int)ceilf(s->end); }

int state_at_frame(const utterance_t *u, int frame, int from) {
    int k = from;
    while (k + 1 < u->states && frame >= u->state[k].end) k++;
    while (k > 0 && frame < u->state[k].start) k--;
    return k;
}

/* Where a frame of state s lies in its unit: between *at and the next, by the returned share.
 * Frames beside the state take the nearest end. */
static float place(const pack_t *p, const state_t *s, int frame, int *at) {
    const unit_t *q = &p->units[s->unit];
    const int a = first_frame(s), len = end_frame(s) - a, n = q->len;
    float x;
    if (len > n) x = (float)(frame - a) * (n - 1) / (len - 1);
    else if (len > 1) x = (frame - a + 0.5f) / len * n - 0.5f;
    else x = (n - 1) * 0.5f;
    if (x < 0) x = 0;
    if (x > n - 1) x = n - 1;
    const int j = n > 1 ? min_int((int)x, n - 2) : 0;
    *at = j;
    return n > 1 ? x - j : 0;
}

/* The state nearest to k that has a unit, looked for backwards first; -1 when none has. */
static int nearest_sound(const utterance_t *u, int k) {
    for (int i = k; i >= 0; i--) if (u->state[i].unit != NO_UNIT) return i;
    for (int i = k + 1; i < u->states; i++) if (u->state[i].unit != NO_UNIT) return i;
    return -1;
}

/* The spectrum of frame i of a unit. Neighbouring frames are asked for again and again. */
static const float *cached_lsf(wren_t *v, uint16_t unit, int i, const spot_t *spot) {
    const uint32_t frame = unit * 256u + (uint32_t)i;
    const int slot = i % LSF_CACHE;
    if (v->r.cached_frame[slot] != frame) {
        spot_lsf(&v->pack, spot, v->r.cached_lsf[slot], v->pack.order);
        v->r.cached_frame[slot] = frame;
    }
    return v->r.cached_lsf[slot];
}

/* Silence, with a flat spectrum. */
static void neutral_frame(float *out, int order) {
    for (int c = 0; c < order; c++) out[c] = 3.1f * (c + 1) / (order + 1);
    out[order] = SILENCE_DB;
}

/* Real spectra reach over most of 0..pi; one that does not, or goes beyond, is none. */
static bool spectrum_valid(const float *lsf, int order) { return lsf[order - 1] > LSF_TOP_MIN && lsf[order - 1] < WREN_PI; }

/* A frame of the track of state k by itself: out[0..order) the spectrum, out[order] the level. */
static void track_frame(wren_t *v, int frame, int k, float *out) {
    const pack_t *p = &v->pack;
    const int order = p->order;
    k = nearest_sound(&v->u, k);
    if (k < 0) {
        neutral_frame(out, order);
        return;
    }
    const uint16_t unit = v->u.state[k].unit;
    const unit_t *q = &p->units[unit];
    int at;
    const float f = place(p, &v->u.state[k], frame, &at);
    /* Between two frames; in voiced sound over their neighbours too: measured tracks tremble from
     * frame to frame, and that is heard as a rattle under a high voice. */
    const spot_t here = unit_spot(p, q, at);
    const bool voiced = spot_pitch(p, &here) > 0;
    const int width = voiced ? 2 : 1;
    float weight = 0;
    for (int c = 0; c <= order; c++) out[c] = 0;
    for (int d = 1 - width; d <= width; d++) {
        const int i = at + d;
        const float w = width - fabsf(d - f);
        if (w <= 0 || i < 0 || i >= q->len) continue;
        const spot_t spot = unit_spot(p, q, i);
        if (voiced && !(spot_pitch(p, &spot) > 0)) continue;
        const float *lsf = cached_lsf(v, unit, i, &spot);
        for (int c = 0; c < order; c++) out[c] += w * lsf[c];
        out[order] += w * spot_level(p, &spot);
        weight += w;
    }
    for (int c = 0; c <= order; c++) out[c] /= weight;
    /* Damaged: such a spectrum would ring at full level. */
    if (!spectrum_valid(out, order)) { neutral_frame(out, order); return; }
    out[order] += LEVEL_CORRECTION * clamp_float(state_usual_level(v, k) - unit_level(q), -LEVEL_OFF_MAX, LEVEL_OFF_MAX);
}

float frame_noise_share(const wren_t *v, int frame, int state) {
    const pack_t *p = &v->pack;
    if (frame >= v->u.frames) return -1;
    const state_t *s = &v->u.state[state_at_frame(&v->u, frame, state)];
    if (!s->kind || s->unit == NO_UNIT) return -1;
    const unit_t *q = &p->units[s->unit];
    int at;
    const float f = place(p, s, frame, &at);
    const spot_t here = unit_spot(p, q, at), next = f > 0 ? unit_spot(p, q, at + 1) : here; /* there may be no next frame */
    const float voiced = (1 - f) * (spot_pitch(p, &here) > 0) + f * (spot_pitch(p, &next) > 0);
    if (voiced <= 0.5f) return -1;
    const float noise = spot_noise(p, &here);
    return noise + f * (spot_noise(p, &next) - noise);
}

/* The step at the join in front of a frame, the first one of state k. */
static const float *join_step(wren_t *v, int frame, int k) {
    render_t *r = &v->r;
    const int order = v->pack.order, slot = frame % JOIN_CACHE;
    float *step = r->join_step[slot], before[ORDER_MAX + 1];
    if (r->join_frame[slot] == frame) return step;
    track_frame(v, frame, k, step);
    track_frame(v, frame - 1, state_at_frame(&v->u, frame - 1, k), before);
    for (int c = 0; c <= order; c++) step[c] -= before[c];
    if (fabsf(step[order]) > JOIN_STEP_MAX) memset(step, 0, sizeof r->join_step[slot]);
    r->join_frame[slot] = frame;
    return step;
}

/* Spreads the steps at the joins near a frame of state k. */
static void spread_joins(wren_t *v, int frame, int k, float *out) {
    const utterance_t *u = &v->u;
    for (int q = k > 2 ? k - 2 : 1; q <= k + 3 && q < u->states; q++) {
        const state_t *s = &u->state[q], *before = s - 1;
        if (!s->kind || !before->kind || v->pack.units[before->unit].next == s->unit) continue;
        const int join = first_frame(s), d = frame - join;
        if (join < 1 || join >= u->frames || end_frame(s) <= join || d >= JOIN_SPREAD || d < -JOIN_SPREAD) continue;
        const float w = d >= 0 ? -0.5f * (1 - (d + 0.5f) / JOIN_SPREAD) : 0.5f * (1 - (-d - 0.5f) / JOIN_SPREAD);
        const float *step = join_step(v, join, q);
        for (int c = 0; c <= v->pack.order; c++) out[c] += w * step[c];
    }
}

/* dB to take away: a track from inside a phrase at its edge swells and dies away. */
static float edge_fade(const wren_t *v, int frame, int k) {
    static const float SWELL[4] = {22, 11, 5, 2}, FADE[5] = {22, 15, 9, 5, 2};
    const utterance_t *u = &v->u;
    const state_t *s = &u->state[k];
    if (s->unit == NO_UNIT) return 0;
    const unit_t *q = &v->pack.units[s->unit];
    const int from_start = frame - first_frame(s), to_end = end_frame(s) - 1 - frame;
    float db = 0;
    if (q->left && (k == 0 || !s[-1].kind) && from_start < 4) db += SWELL[from_start < 0 ? 0 : from_start];
    if (q->right && (k + 1 >= u->states || !s[1].kind) && to_end < 5) db += FADE[to_end < 0 ? 0 : to_end];
    return db;
}

/* The frequencies in order and not on top of each other, else the filter would ring or burst. */
static void keep_apart(float *lsf, int order) {
    for (int pass = 0; pass < 2; pass++) for (int c = 0; c + 1 < order; c++) {
        const float d = LSF_GAP - (lsf[c + 1] - lsf[c]);
        if (d > 0) { lsf[c] -= d / 2; lsf[c + 1] += d / 2; }
    }
    for (int c = 1; c < order; c++) if (lsf[c] < lsf[c - 1] + LSF_GAP_MIN) lsf[c] = lsf[c - 1] + LSF_GAP_MIN;
    if (lsf[0] < LSF_MIN) lsf[0] = LSF_MIN;
}

/* A pause: the last sound dies away, with the spectrum of the nearest one. */
static void pause_frame(wren_t *v, int frame, int k, float *out) {
    const utterance_t *u = &v->u;
    const int before = first_frame(&u->state[k]) - 1, after = end_frame(&u->state[k]);
    const bool take_next = k + 1 < u->states && (k == 0 || after - frame < frame - before);
    const int near = take_next ? after : before, state = take_next ? k + 1 : k - 1;
    if (state >= 0 && near >= 0) track_frame(v, near, state_at_frame(u, near, state), out);
    else track_frame(v, frame, k, out);
    v->r.level = fmaxf(fminf(v->r.level, PAUSE_LEVEL) - PAUSE_FALL, SILENCE_DB);
}

void frame_make(wren_t *v, int frame, float *lsf, float *level) {
    const int order = v->pack.order;
    float out[ORDER_MAX + 1];
    if (frame >= v->u.frames) frame = v->u.frames - 1;
    const int k = v->r.state = state_at_frame(&v->u, frame, v->r.state);
    if (!v->u.state[k].kind) {
        pause_frame(v, frame, k, out);
    } else {
        track_frame(v, frame, k, out);
        spread_joins(v, frame, k, out);
        out[order] -= edge_fade(v, frame, k);
        keep_apart(out, order);
        v->r.level = out[order];
    }
    memcpy(lsf, out, sizeof(float) * (size_t)order);
    *level = v->r.level;
}
