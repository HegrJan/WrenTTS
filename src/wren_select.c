/* The choice of the tracks: for every state of the utterance the unit that fits best, by itself
 * and to its neighbours (dynamic programming over a shortlist per state). */
#include "wren_internal.h"

#include <math.h>

/* What counts against a unit; found by listening tests and a speech recogniser. */
#define COST_LIKENESS 0.01f    /* per percent a neighbour differs from the recorded one */
#define COST_ROUGH 0.04f       /* per step of unsteadiness */
#define COST_EDGE 1.0f         /* phrases begin and end softly only in tracks that did */
#define COST_STRESS 0.4f
#define COST_FINAL 0.4f
#define COST_LENGTH 0.7f       /* per factor e */
#define COST_PITCH 1.0f        /* per octave */
#define LEVEL_SCALE 8          /* dB per 1 */
#define COST_LEVEL_MAX 1.5f
#define COST_CUT 0.6f          /* a join as such */
#define COST_CUT_CLOSURE 0.3f  /* of that in front of a closure: nothing is lost in its silence */
#define COST_JOIN 0.7f         /* times the step in spectrum and level */
#define BONUS_RUN 0.3f         /* per following state the recording goes on with */
#define RUN_MAX 6
#define FAR 1e9f
#define ROUNDING 1e-4f          /* more than sums of costs differ by the order they are added in */

typedef struct { float value[JOIN_DIM + 1]; } edge_t; /* spectrum and level at an end of a unit */

/* One column of the dynamic programming. */
typedef struct {
    int count;
    float cost[CANDIDATES];
    edge_t end[CANDIDATES]; /* where the units end, */
    bool end_read[CANDIDATES]; /* read from flash when first needed */
    uint16_t next[CANDIDATES]; /* the units that followed them in the recording */
} column_t;

bool state_is_final(const utterance_t *u, int k) {
    return k + 1 >= u->states || !u->state[k + 1].kind || (k + 2 < u->states && !u->state[k + 2].kind);
}

float state_usual_level(const wren_t *v, int k) {
    const state_t *s = &v->u.state[k];
    return v->pack.levels[s->kind][(s->stress ? 2 : 0) + state_is_final(&v->u, k)];
}

static bool unit_is_kind(const pack_t *p, int unit, int kind) {
    return unit != NO_UNIT && unit >= p->first_unit[kind] && unit < p->first_unit[kind + 1];
}

static bool starts_phrase(const utterance_t *u, int k) { return k == 0 || !u->state[k - 1].kind; }

static float state_length(const state_t *s) { return fmaxf(s->end - s->start, 1); }

/* With how many of the next states the recording of the unit goes on, RUN_MAX when up to the end. */
static int run_length(const wren_t *v, int unit, int k) {
    const pack_t *p = &v->pack;
    int n = 0;
    while (n < RUN_MAX && k + 1 < v->u.states) {
        const int next = p->units[unit].next, kind = v->u.state[++k].kind;
        if (next == NO_UNIT) return !kind && !p->units[unit].right ? RUN_MAX : n; /* both end here */
        if (!kind || !unit_is_kind(p, next, kind)) return n;
        unit = next;
        n++;
    }
    return k + 1 >= v->u.states ? RUN_MAX : n;
}

/* A phrase that was recorded as a whole, from silence to silence, is taken as it is, without a
 * join. Of several recordings the one marked best (the least rough first unit), then the one
 * with the best fitting lengths. Returns the end of the phrase, or k when there is none. */
static int find_whole_phrase(const wren_t *v, int k, uint16_t *first) {
    const pack_t *p = &v->pack;
    const state_t *state = v->u.state;
    int end = k;
    while (end < v->u.states && state[end].kind) end++;
    float best = FAR;
    for (int start = p->first_unit[state[k].kind]; start < p->first_unit[state[k].kind + 1]; start++) {
        if (p->units[start].left) continue;
        int unit = start, j = k + 1;
        while (j < end && unit_is_kind(p, p->units[unit].next, state[j].kind)) {
            unit = p->units[unit].next;
            j++;
        }
        if (j < end || p->units[unit].right) continue;
        float cost = (p->units[start].flags >> UNIT_ROUGH_SHIFT) * 100.0f;
        for (j = k, unit = start; j < end; j++, unit = p->units[unit].next) cost += fabsf(logf(p->units[unit].len / state_length(&state[j])));
        if (cost < best) { best = cost; *first = (uint16_t)start; }
    }
    return best < FAR ? end : k;
}

static int cheapest(const column_t *c) {
    int best = 0;
    for (int i = 1; i < c->count; i++) if (c->cost[i] < c->cost[best]) best = i;
    return best;
}

/* The only possibility of state k: a pause, or the next unit of a whole phrase. */
static void take(utterance_t *u, int k, uint16_t unit, const column_t *previous, column_t *current) {
    const int best = cheapest(previous);
    u->candidate[k][0] = unit;
    u->back[k][0] = (uint8_t)best;
    current->cost[0] = previous->count ? previous->cost[best] : 0;
    current->next[0] = NO_UNIT; /* what follows is chosen anew */
    current->end_read[0] = false;
    current->count = 1;
}

/* The units of a kind that go on where a candidate of the state before ends, ascending. */
static int find_continuing(const column_t *previous, int first, int end, uint16_t *unit) {
    int n = 0;
    for (int i = 0; i < previous->count; i++) {
        const uint16_t next = previous->next[i];
        if (next == NO_UNIT || next < first || next >= end) continue;
        int at = n++;
        for (; at > 0 && unit[at - 1] > next; at--) unit[at] = unit[at - 1];
        unit[at] = next;
    }
    return n;
}

/* The candidates of state k by their own cost, left in current->cost. */
static void shortlist(wren_t *v, int k, const column_t *previous, column_t *current) {
    const pack_t *p = &v->pack;
    utterance_t *u = &v->u;
    const state_t *s = &u->state[k];
    const int left = k ? u->state[k - 1].kind : 0, right = k + 1 < u->states ? u->state[k + 1].kind : 0;
    const bool final = state_is_final(u, k);
    const float length = logf(state_length(s)), level = state_usual_level(v, k);
    const float pitch = u->rule_pitch[(int)((s->start + s->end) / 2)] / PITCH_ONE;
    const uint8_t *unlike_left = p->likeness + left * p->kinds, *unlike_right = p->likeness + right * p->kinds;
    float rank[CANDIDATES]; /* cost less the bonus for a long run: the best by themselves would leave out whole words */
    float own_cost[CANDIDATES];
    uint16_t unit[CANDIDATES];
    uint8_t slot[CANDIDATES]; /* where these two have the candidate of a rank */
    int n = 0;

    /* Most units are out by their neighbours and flags alone. A bonus for a long run can only
     * save those recorded in front of the same sound. */
    const int first = p->first_unit[s->kind], end = p->first_unit[s->kind + 1];
    uint16_t continuing[CANDIDATES + 1];
    continuing[find_continuing(previous, first, end, continuing)] = NO_UNIT;
    const uint16_t *continues = continuing;
    float left_cost[NO_PHONE], right_cost[NO_PHONE], flag_cost[4];
    for (int i = 0; i < p->kinds; i++) {
        left_cost[i] = unlike_left[i] * COST_LIKENESS + COST_EDGE * (!left != !i);
        right_cost[i] = unlike_right[i] * COST_LIKENESS + COST_EDGE * (!right != !i) - (i == right ? RUN_MAX * BONUS_RUN : 0) - ROUNDING;
    }
    for (int i = 0; i < 4; i++) flag_cost[i] = ((s->stress != 0) != ((i & UNIT_STRESSED) != 0)) * COST_STRESS + (final != ((i & UNIT_FINAL) != 0)) * COST_FINAL;

    for (int i = first; i < end; i++) {
        const unit_t *q = &p->units[i];
        const bool goes_on = i == *continues;
        if (goes_on) {
            while (*continues == i) continues++;
        } else if (n == CANDIDATES) {
            float least = left_cost[q->left] + right_cost[q->right] + flag_cost[q->flags & 3] + (q->flags >> UNIT_ROUGH_SHIFT) * COST_ROUGH;
            if (least >= rank[n - 1]) continue;
            least += COST_LENGTH * fabsf(v->log_len[q->len] - length);
            if (least >= rank[n - 1]) continue;
        }
        float cost = (unlike_left[q->left] + unlike_right[q->right]) * COST_LIKENESS + (q->flags >> UNIT_ROUGH_SHIFT) * COST_ROUGH;
        cost += COST_EDGE * ((!left != !q->left) + (!right != !q->right));
        if ((s->stress != 0) != ((q->flags & UNIT_STRESSED) != 0)) cost += COST_STRESS;
        if (final != ((q->flags & UNIT_FINAL) != 0)) cost += COST_FINAL;
        cost += COST_LENGTH * fabsf(v->log_len[q->len] - length);
        const float off = fabsf(unit_level(q) - level) / LEVEL_SCALE;
        cost += off < COST_LEVEL_MAX ? off : COST_LEVEL_MAX;
        if (q->pitch) cost += COST_PITCH * fabsf(stored_pitch(q->pitch) - pitch);
        if (n == CANDIDATES && cost - RUN_MAX * BONUS_RUN >= rank[n - 1]) continue;

        float r = cost;
        if (q->right == right || k + 1 >= u->states) r -= run_length(v, i, k) * BONUS_RUN;
        if (goes_on) r -= 3 * BONUS_RUN;
        if (n == CANDIDATES && r >= rank[n - 1]) continue;
        const bool full = n == CANDIDATES;
        int at = full ? n - 1 : n++;
        const uint8_t free = full ? slot[at] : (uint8_t)at; /* of the one that drops out */
        for (; at > 0 && rank[at - 1] > r; at--) {
            rank[at] = rank[at - 1];
            slot[at] = slot[at - 1];
        }
        rank[at] = r;
        slot[at] = free;
        own_cost[free] = cost;
        unit[free] = (uint16_t)i;
    }
    for (int i = 0; i < n; i++) {
        current->cost[i] = own_cost[slot[i]];
        u->candidate[k][i] = unit[slot[i]];
    }
    current->count = n;
}

static void read_edge(const pack_t *p, const unit_t *q, int frame, edge_t *e) {
    const spot_t spot = unit_spot(p, q, frame);
    spot_lsf(p, &spot, e->value, JOIN_DIM);
    e->value[JOIN_DIM] = spot_level(p, &spot);
}

static const edge_t *unit_end(const pack_t *p, int unit, column_t *c, int i) {
    if (!c->end_read[i]) {
        read_edge(p, &p->units[unit], p->units[unit].len - 1, &c->end[i]);
        c->end_read[i] = true;
    }
    return &c->end[i];
}

/* FAR when it is above limit; most are, and that shows early. */
static float join_cost(const edge_t *a, const edge_t *b, float limit) {
    const float level = (a->value[JOIN_DIM] - b->value[JOIN_DIM]) / 12;
    const float most = (limit + ROUNDING) * (limit + ROUNDING) / (COST_JOIN * COST_JOIN) - level * level;
    float sum = 0;
    for (int i = 0; i < JOIN_DIM; i += 4) {
        for (int j = i; j < i + 4; j++) { const float d = a->value[j] - b->value[j]; sum += d * d; }
        if (sum * 64 > most) return FAR;
    }
    return COST_JOIN * sqrtf(sum * 64 + level * level);
}

/* The numbers of the candidates, the cheapest first. */
static void sort_by_cost(const column_t *c, uint8_t *order) {
    for (int i = 0; i < c->count; i++) {
        int at = i;
        for (; at > 0 && c->cost[order[at - 1]] > c->cost[i]; at--) order[at] = order[at - 1];
        order[at] = (uint8_t)i;
    }
}

/* Adds to every candidate of state k the cheapest way to it. */
static void connect(wren_t *v, int k, column_t *previous, column_t *current) {
    const pack_t *p = &v->pack;
    utterance_t *u = &v->u;
    const bool after_pause = starts_phrase(u, k);
    const float cut = COST_CUT * (u->state[k].part == PART_CLOSURE ? COST_CUT_CLOSURE : 1);
    uint8_t order[CANDIDATES] = {0};
    if (!after_pause) sort_by_cost(previous, order);
    for (int j = 0; j < current->count; j++) {
        const unit_t *q = &p->units[u->candidate[k][j]];
        float best = FAR;
        int from = 0;
        if (after_pause) {
            best = previous->count ? previous->cost[0] : 0;
        } else {
            edge_t start;
            bool start_read = false;
            for (int n = 0; n < previous->count; n++) {
                const int i = order[n], before = u->candidate[k - 1][i];
                float cost = previous->cost[i];
                if (cost >= best) break;
                if (previous->next[i] != u->candidate[k][j]) {
                    if (cost + cut >= best) continue; /* lost already, whatever the join is like */
                    if (!start_read) read_edge(p, q, 0, &start);
                    start_read = true;
                    cost += cut + join_cost(unit_end(p, before, previous, i), &start, best - cost - cut);
                }
                if (cost < best) { best = cost; from = i; }
            }
        }
        current->cost[j] += best;
        u->back[k][j] = (uint8_t)from;
        current->end_read[j] = false;
        current->next[j] = q->next;
    }
}

void select_units(wren_t *v) {
    utterance_t *u = &v->u;
    column_t column[2];
    column[1].count = 0;
    int whole_end = 0;          /* states before it belong to a whole phrase, */
    uint16_t whole_unit = NO_UNIT; /* the next of them takes this unit */
    for (int k = 0; k < u->states; k++) {
        state_t *s = &u->state[k];
        column_t *current = &column[k & 1];
        column_t *previous = &column[!(k & 1)];
        if (s->kind && k >= whole_end && starts_phrase(u, k)) whole_end = find_whole_phrase(v, k, &whole_unit);
        if (s->kind && k < whole_end) {
            take(u, k, whole_unit, previous, current);
            whole_unit = v->pack.units[whole_unit].next;
            continue;
        }
        if (s->kind) {
            shortlist(v, k, previous, current);
            if (current->count) { connect(v, k, previous, current); continue; }
            s->kind = 0; /* the voice has no such sound */
        }
        take(u, k, NO_UNIT, previous, current);
    }
    int best = cheapest(&column[(u->states - 1) & 1]);
    for (int k = u->states - 1; k >= 0; k--) {
        u->state[k].unit = u->candidate[k][best];
        best = u->back[k][best];
    }
}
