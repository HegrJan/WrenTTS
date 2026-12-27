/* The WrenTTS engine: speech from phonemes, with a voice kept in flash. Plain C, no espeak-ng.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A voice pack holds short tracks measured on recorded speech: the spectrum every 5 ms as line
 * spectral frequencies, with level, pitch and noise. Rules in the pack give the timing and the
 * melody, the best fitting tracks are chosen and joined, and a pulse-and-noise source sounds
 * them through an all-pole filter.
 *
 * No allocation, no globals: everything is in the wren_t the caller provides. Not reentrant for
 * one wren_t; several of them are independent. */
#ifndef WREN_ENGINE_H
#define WREN_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WREN_SAMPLE_RATE 22050

/* Working memory of one synthesizer: wren_size() bytes, aligned for a double. It points into itself:
 * not to be copied or moved. */
typedef struct wren wren_t;
size_t wren_size(void);

/* Opens a voice pack, which stays where it is and must outlive v. False, and nothing to speak
 * with, when it is not a whole and consistent pack; no pack that is accepted can make the
 * synthesizer read outside of it. pack must be aligned to 4 bytes. */
bool wren_init(wren_t *v, const void *pack, size_t size);

/* How the speaker of the pack sounds. {1, 0, 1, 0, 0} is the recorded one. */
typedef struct {
    float warp;   /* length of the vocal tract: resonances times this, 0.8..1.25 */
    float semis;  /* pitch in semitones */
    float expr;   /* melody: above 1 livelier, below 1 flatter */
    float breath; /* above 0 adds noise to the highs */
    float bright; /* 0..0.2: less bass, more highs */
} wren_speaker_t;
/* Values out of range are held at the limit. Ends the current utterance. */
void wren_set_speaker(wren_t *v, const wren_speaker_t *speaker);

/* Prepares the next utterance.
 * ipa: phonemes as espeak-ng writes them in UTF-8, '_' between phonemes, ' ' between words, each
 * clause ended by ',' or '.'. speed 1 is the pace of the recordings, more is faster (0.25..4).
 * rest: what did not fit into one utterance (about 170 phonemes or 14 s), cut between words;
 * NULL when everything did. False when there is nothing to say; rest is then NULL. */
bool wren_start(wren_t *v, const char *ipa, float speed, const char **rest);

/* The next samples, at most n; 0 at the end of the utterance. gain 1 is the recorded level,
 * peaks are rounded off below full scale. */
size_t wren_read(wren_t *v, int16_t *out, size_t n, float gain);

#ifdef __cplusplus
}
#endif
#endif
