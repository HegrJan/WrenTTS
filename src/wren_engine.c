/* The interface of the engine, and the way from phonemes to the first sample. */
#include "wren_internal.h"

#include <math.h>
#include <string.h>

size_t wren_size(void) { return sizeof(wren_t); }

bool wren_init(wren_t *v, const void *pack, size_t size) {
    static const wren_speaker_t RECORDED = {1, 0, 1, 0, 0};
    memset(v, 0, sizeof *v);
    if (!pack_open(&v->pack, pack, size)) return false;
    for (int c = 0; c < JOIN_DIM; c++) {
        memcpy(v->join_codebook[c], v->pack.codebook[c], sizeof v->join_codebook[c]);
        v->pack.codebook[c] = v->join_codebook[c];
    }
    for (int i = 1; i < 256; i++) v->log_len[i] = logf((float)i);
    wren_set_speaker(v, &RECORDED);
    return true;
}

bool wren_start(wren_t *v, const char *ipa, float speed, const char **rest) {
    v->u.frames = 0; /* nothing to read */
    *rest = NULL;
    if (!v->pack.head || !ipa) return false;
    if (!(speed > 0)) speed = 1;
    speed = clamp_float(speed, 0.25f, 4);
    /* As many whole words as fit: first by their number, then by the time they take. */
    for (int max_phones = PHONES_MAX; max_phones > 2;) {
        if (!prosody_parse(v, ipa, speed, max_phones, rest)) break;
        const int planned = prosody_plan(v, speed);
        if (planned == v->u.phones) {
            select_units(v);
            if (melody_blend(v, speed)) {
                melody_smooth(v);
                render_start(v);
                return true;
            }
        }
        max_phones = planned < v->u.phones ? planned : planned * 3 / 4;
    }
    v->u.frames = 0;
    *rest = NULL;
    return false;
}
