/* Sound: a pulse per period with breath in the highs, or plain noise, through an all-pole filter
 * that glides from frame to frame. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

#define NOISE_SCALE (1.7320508f / 2147483648.0f) /* of an int32, to a mean square of 1 */
#define BREATH_LP 0.5095f    /* one-pole low passes at 2.5 kHz */
#define HIGHPASS 0.985f
#define TILT 0.9f            /* de-emphasis: the tracks were measured with this pre-emphasis */
/* Period in samples of the source: the longest that fits into the ring, and one far above any voice */
#define PERIOD_MAX 600
#define PERIOD_MIN 20
/* A pitch period of this many samples and more sounds full enough to hide the breath, */
#define THIN_FROM 165
#define THIN_OVER 35 /* and one shorter by this not at all */
#define LIMIT 0.8f           /* above it peaks are rounded off */
#define BURST_RISE 10        /* dB from frame to frame that a sharp burst takes at once */

/* A frame, the pulse's reach on both sides and the longest period fit into the ring. */
_Static_assert(HOP_MAX * 4 >= WREN_HOP * 5 && HOP_MAX % 2 == 0, "longest frame"); /* at WARP_MAX, 5 / 4 */
_Static_assert(HOP_MAX + PULSE_CENTRE + PERIOD_MAX <= EXCITATION_LEN, "source ring");

static float white_noise(render_t *r) {
    uint32_t x = r->random;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->random = x;
    return (float)(int32_t)x * NOISE_SCALE;
}

/* Two one-pole low passes in a row, updated in place. */
static inline float lowpass2(float state[2], float x) {
    state[0] += BREATH_LP * (x - state[0]);
    state[1] += BREATH_LP * (state[0] - state[1]);
    return state[1];
}

/* One period: the pulse, between two samples, and breath over the period. */
static void add_pulse(wren_t *v, float noise) {
    render_t *r = &v->r;
    const int at = (int)r->pulse_time, start = at - PULSE_CENTRE;
    const float pitch = v->u.pitch[(int)(r->pulse_time / v->hop)] / PITCH_ONE;
    const float period = clamp_float(WREN_SAMPLE_RATE * v->speaker.warp / exp2f(pitch), PERIOD_MIN, PERIOD_MAX);
    noise = 1 - (1 - noise) * v->breath_keep;
    const float amp = sqrtf(period), f = (float)(r->pulse_time - (double)at), now = amp * (1 - f), late = amp * f;
    const float high = sqrtf(1 - noise * noise), *low_pulse = v->pack.pulse, *high_pulse = low_pulse + PULSE_LEN;
    for (int k = start < 0 ? -start : 1; k < PULSE_LEN - 1; k++) {
        r->excitation[(unsigned)(start + k) % EXCITATION_LEN] += now * (low_pulse[k] + high * high_pulse[k]) + late * (low_pulse[k - 1] + high * high_pulse[k - 1]);
    }
    /* The breath must stay above the harmonics of a high voice, which are too far apart to hide it. */
    const float thin = clamp_float((THIN_FROM - period / v->speaker.warp) / THIN_OVER, 0, 1);
    for (int k = 0; k < (int)period; k++) {
        float x = white_noise(r);
        x -= lowpass2(r->breath_lp, x);
        float y = x;
        y -= lowpass2(r->thin_lp, y);
        y -= lowpass2(r->thin_lp + 2, y);
        r->excitation[(unsigned)(at + k) % EXCITATION_LEN] += noise * (x + thin * (y - x));
    }
    r->pulse_time += (double)period;
}

static void add_noise(wren_t *v) {
    render_t *r = &v->r;
    const int at = (int)r->pulse_time;
    for (int k = 0; k < v->hop / 2; k++) {
        const float x = white_noise(r);
        lowpass2(r->breath_lp, x);
        r->excitation[(unsigned)(at + k) % EXCITATION_LEN] += x;
    }
    r->pulse_time += v->hop / 2;
}

/* The source up to a sample. */
static void excite(wren_t *v, int end) {
    while (v->r.pulse_time < end) {
        const float noise = frame_noise_share(v, (int)(v->r.pulse_time / v->hop), v->r.state);
        if (noise >= 0) add_pulse(v, noise);
        else add_noise(v);
    }
}

/* All-pole filter 1/A straight from the line spectral frequencies: A = (P + Q) / 2, P and Q being
 * products of (1 - 2 cos w z^-1 + z^-2). Sound in single precision, where the usual coefficients
 * are not. One sample; now is the sample's number % 2, a constant so that the compiler makes
 * a loop for each. The coefficients glide along. */
static inline __attribute__((always_inline)) float all_pole(render_t *r, float x, int sections, const int now) {
    const int before = !now;
    const float y1 = r->y[before], y2 = r->y[now];
    float p = 0, q = 0;
    section_t *s = r->section;
    for (int i = 0; i < sections; i++, s++) {
        /* What a section holds is the output plus its partial sum, one and two samples back. */
        const float p2 = y2 + s->tap[now][0], q2 = y2 + s->tap[now][1];
        s->tap[now][0] = p;
        s->tap[now][1] = q;
        p += s->coef[0] * (y1 + s->tap[before][0]) + p2;
        q += s->coef[1] * (y1 + s->tap[before][1]) + q2;
        s->coef[0] += s->step[0];
        s->coef[1] += s->step[1];
    }
    r->last_tap[now][0] = p;
    r->last_tap[now][1] = q;
    p += y1 + r->last_tap[before][0];
    q -= y1 + r->last_tap[before][1];
    return r->y[now] = x - 0.5f * (p + q);
}

/* -2 cos w for 0..pi, by the sine of half the distance to the nearer end, which keeps the precision there. */
static inline float section_coef(float w) {
    const bool upper = w > WREN_PI / 2;
    const float x = 0.5f * (upper ? WREN_PI - w : w), z = x * x;
    const float sine = x + x * z * (-1.6666654611e-1f + z * (8.3321608736e-3f + z * (-1.9515295891e-4f)));
    const float c = 4 * sine * sine - 2;
    return upper ? -c : c;
}

/* The next frame becomes the one to glide to. */
static void next_frame(wren_t *v) {
    render_t *r = &v->r;
    memcpy(r->lsf[0], r->lsf[1], sizeof r->lsf[0]);
    r->gain[0] = r->gain[1];
    frame_make(v, r->sample / v->hop + 1, r->lsf[1], &r->gain[1]);
    excite(v, r->sample + v->hop + PULSE_CENTRE);
}

/* Steps of the coefficients and the gain that reach the share f of the way in n samples: the
 * filter's memory only fits slow changes. */
static void set_glide(wren_t *v, float f, int n) {
    render_t *r = &v->r;
    const float per_sample = 1.0f / n;
    for (int i = 0; i < v->pack.order / 2; i++) for (int h = 0; h < 2; h++) {
        const int c = 2 * r->order[i] + h;
        section_t *s = &r->section[i];
        s->step[h] = (section_coef(r->lsf[0][c] + f * (r->lsf[1][c] - r->lsf[0][c])) - s->coef[h]) * per_sample;
    }
    r->amp_step = (expf(DB_TO_NEPER * (r->gain[0] + f * (r->gain[1] - r->gain[0]))) - r->amp) * per_sample;
}

/* Half a frame at the voice's own rate. */
static void make_block(wren_t *v) {
    render_t *r = &v->r;
    const int half = v->hop / 2, sections = v->pack.order / 2;
    const bool second = r->sample % v->hop != 0;
    if (!second) next_frame(v);
    set_glide(v, second ? 1.0f : 0.5f, half);
    const state_t *ahead = &v->u.state[r->state];
    if (ahead->sharp && r->sample / v->hop < ahead->start && r->gain[1] - r->gain[0] > BURST_RISE) {
        r->amp = expf(DB_TO_NEPER * r->gain[second]);
        r->amp_step = 0;
    }
    for (int i = 0; i < half; i++) {
        float *source = &r->excitation[(unsigned)r->sample % EXCITATION_LEN];
        const float x = *source * r->amp;
        *source = 0;
        r->amp += r->amp_step;
        const float y = r->sample % 2 ? all_pole(r, x, sections, 1) : all_pole(r, x, sections, 0);
        r->sample++;
        r->deemph = y + v->tilt * r->deemph;
        r->highpass = HIGHPASS * (r->highpass + r->deemph - r->highpass_in);
        r->highpass_in = r->deemph;
        r->block[i] = r->highpass;
    }
    r->block_at = 0;
    r->block_len = half;
}

static inline float next_sample(wren_t *v) {
    if (v->r.block_at == v->r.block_len) make_block(v);
    return v->r.block[v->r.block_at++];
}

/* The length of the vocal tract: the voice runs at a rate of its own, with pitch and timing
 * corrected, and is brought to WREN_SAMPLE_RATE here. All resonances move together and stay as
 * sharp as they were. */
static inline float next_resampled(wren_t *v) {
    render_t *r = &v->r;
    while (r->sinc_pos >= 1) {
        r->sinc_in[r->sinc_at] = r->sinc_in[r->sinc_at + SINC_LEN] = next_sample(v);
        r->sinc_at = (r->sinc_at + 1) & (SINC_LEN - 1);
        r->sinc_pos -= 1;
    }
    const float *x = r->sinc_in + r->sinc_at, at = r->sinc_pos * SINC_PHASES;
    const int phase = (int)at;
    const float *a = v->sinc[phase], *b = v->sinc[phase + 1];
    float low = 0, high = 0;
    for (int k = 0; k < SINC_LEN; k++) {
        low += a[k] * x[k];
        high += b[k] * x[k];
    }
    r->sinc_pos += v->speaker.warp;
    return low + (at - (float)phase) * (high - low);
}

/* A windowed sinc for every phase, each with the sum 1. */
static void make_sinc(wren_t *v) {
    const float cutoff = v->speaker.warp > 1 ? 1 / v->speaker.warp : 1;
    for (int p = 0; p <= SINC_PHASES; p++) {
        float *w = v->sinc[p], sum = 0;
        for (int k = 0; k < SINC_LEN; k++) {
            const float d = (float)p / SINC_PHASES + SINC_LEN / 2 - 1 - k, a = d / (SINC_LEN / 2), window = 1 - a * a;
            const float sinc = fabsf(d) < 1e-3f ? cutoff : sinf(WREN_PI * cutoff * d) / (WREN_PI * d);
            w[k] = window > 0 ? sinc * window * window : 0;
            sum += w[k];
        }
        for (int k = 0; k < SINC_LEN; k++) w[k] /= sum;
    }
}

static int16_t to_sample(float x) {
    float peak = fabsf(x);
    if (peak > LIMIT) {
        peak = LIMIT + (1 - LIMIT) * tanhf((peak - LIMIT) * 5);
        x = x < 0 ? -peak : peak;
    }
    x = clamp_float(x, -1, 1) * 32767;
    return (int16_t)(x < 0 ? x - 0.5f : x + 0.5f);
}

/* The order of the filter's sections: neighbours far apart, so that the partial products stay small. */
static void order_sections(uint8_t *out, int sections) {
    static const uint8_t FIRST[4] = {0, 2, 1, 3};
    int n = 0;
    for (int j = 0; j < 4; j++) for (int i = FIRST[j]; i < sections; i += 4) out[n++] = (uint8_t)i;
}

void render_start(wren_t *v) {
    render_t *r = &v->r;
    memset(r, 0, sizeof *r);
    r->random = 0x2545F491u; /* the same words always sound the same */
    r->level = SILENCE_DB;
    for (int i = 0; i < JOIN_CACHE; i++) r->join_frame[i] = -1;
    for (int i = 0; i < LSF_CACHE; i++) r->cached_frame[i] = NO_FRAME;
    order_sections(r->order, v->pack.order / 2);
    frame_make(v, 0, r->lsf[1], &r->gain[1]);
    memcpy(r->lsf[0], r->lsf[1], sizeof r->lsf[0]);
    r->gain[0] = r->gain[1];
    for (int i = 0; i < v->pack.order / 2; i++) for (int h = 0; h < 2; h++) r->section[i].coef[h] = section_coef(r->lsf[0][2 * r->order[i] + h]);
    r->amp = expf(DB_TO_NEPER * r->gain[0]);
}

void wren_set_speaker(wren_t *v, const wren_speaker_t *speaker) {
    wren_speaker_t *s = &v->speaker;
    *s = *speaker;
    s->warp = clamp_float(s->warp, WARP_MIN, WARP_MAX);
    s->semis = clamp_float(s->semis, -24, 24);
    s->expr = clamp_float(s->expr, 0, 4);
    s->breath = clamp_float(s->breath, 0, 100);
    s->bright = clamp_float(s->bright, 0, 0.2f);
    v->hop = 2 * (int)(WREN_HOP / 2 * s->warp + 0.5f);
    v->tilt = TILT - s->bright;
    v->breath_keep = 1 / (1 + s->breath);
    make_sinc(v);
    v->u.frames = 0; /* the current utterance was planned for the old one */
}

/* How many samples at the voice's own rate have been used. */
static inline int samples_used(const render_t *r) { return r->sample - (r->block_len - r->block_at); }

size_t wren_read(wren_t *v, int16_t *out, size_t n, float gain) {
    if (!v->u.frames) return 0;
    const int end = (v->u.frames - 1) * v->hop - 2;
    const bool own_rate = v->speaker.warp != 1;
    size_t done = 0;
    while (done < n && samples_used(&v->r) < end) {
        out[done++] = to_sample((own_rate ? next_resampled(v) : next_sample(v)) * gain);
    }
    return done;
}
