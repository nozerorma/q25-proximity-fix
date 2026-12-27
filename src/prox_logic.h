/* NEAR/FAR decision for the raw HX32062SE signal. No Android or I/O here, so it can be tested on a PC. */
#pragma once
#include <stdlib.h>
#include <string.h>

typedef struct {
    int near_delta;
    int far_delta;
    int near_debounce;
    int far_debounce;
    int release_drop_min;
    int release_drop_pct;
    int plateau_tol;
    int plateau_samples;
    int far_up_tol;
    int far_up_samples;
} prox_config_t;

#define PROX_MEDIAN 5 /* samples; ignores jumps of up to 2 samples */
#define PROX_SETTLE 10 /* samples before the first baseline is trusted */
/* The baseline falls only to a level held this long (1 s). Picking the phone up makes the signal dip for 0.2 s; taking
 * that dip as the baseline turned the normal level into a permanent NEAR (recorded in tests/pickup_stuck.txt). */
#define PROX_DOWN 20
/* Q25 Toolbox always writes near_debounce=2 (100 ms), which a passing reflection satisfies. */
#define PROX_MIN_NEAR_DEBOUNCE 4

typedef enum { PROX_NONE = 0, PROX_FAR_INIT, PROX_RESUMED, PROX_NEAR_TRIGGER,
               PROX_FAR_NORMAL, PROX_FAR_DROP, PROX_FAR_FACE_UP } prox_change_t;

typedef struct {
    int hist[PROX_MEDIAN];
    int hist_n;      /* samples seen since (re)start, capped at PROX_MEDIAN */
    int hist_pos;
    int started;     /* a baseline exists */
    int settled;     /* the baseline comes from a full filter window */
    int resuming;
    int down[PROX_DOWN];
    int down_n, down_pos;
    int is_near;
    int level;       /* filtered signal */
    int baseline;
    int peak;
    int near_cnt, far_cnt;
    int plateau_anchor, plateau_cnt;
    int up_min, up_max, up_cnt;
    long up_sum;
} prox_state_t;

static int prox_median(const prox_state_t* s) {
    int v[PROX_MEDIAN];
    memcpy(v, s->hist, sizeof(v));
    for (int i = 1; i < s->hist_n; i++) {
        int x = v[i], j = i;
        for (; j > 0 && v[j - 1] > x; j--) v[j] = v[j - 1];
        v[j] = x;
    }
    return v[(s->hist_n - 1) / 2];
}

static void prox_clear_counters(prox_state_t* s) {
    s->near_cnt = s->far_cnt = s->plateau_cnt = s->up_cnt = 0;
}

/* The sensor was switched on. After a short pause the previous state goes on, as if it had never been off:
 * a call that re-requests proximity with the phone at the ear must not take the ear as "nothing in front". */
static void prox_start(prox_state_t* s, int short_pause) {
    if (!short_pause || !s->settled) memset(s, 0, sizeof(*s));
    s->resuming = s->settled;
    s->hist_n = s->hist_pos = s->down_n = s->down_pos = 0;
    prox_clear_counters(s);
}

/* Tolerances grow with the trigger distance: a fixed +-40 is smaller than this sensor's own noise. */
static int prox_tol(int configured, const prox_config_t* c) {
    int scaled = c->near_delta / 4;
    return configured > scaled ? configured : scaled;
}

static void prox_track_down(prox_state_t* s) {
    s->down[s->down_pos] = s->level;
    s->down_pos = (s->down_pos + 1) % PROX_DOWN;
    if (s->down_n < PROX_DOWN && ++s->down_n < PROX_DOWN) return;
    int top = s->down[0];
    for (int i = 1; i < PROX_DOWN; i++) if (s->down[i] > top) top = s->down[i];
    if (top < s->baseline) s->baseline = top;
}

static void prox_track_up(prox_state_t* s, const prox_config_t* c, int face_up) {
    int f = s->level;
    if (f >= s->baseline + c->near_delta && !face_up) { s->up_cnt = 0; return; }
    if (s->up_cnt == 0) { s->up_min = s->up_max = f; s->up_sum = 0; }
    if (f < s->up_min) s->up_min = f;
    if (f > s->up_max) s->up_max = f;
    if (s->up_max - s->up_min > prox_tol(c->far_up_tol, c)) {
        s->up_min = s->up_max = f; s->up_sum = f; s->up_cnt = 1;
        return;
    }
    s->up_sum += f;
    if (++s->up_cnt < c->far_up_samples) return;
    /* Quarter steps: drift is followed in seconds, a pause half way to the ear is not taken as the new "far". */
    int gap = (int)(s->up_sum / s->up_cnt) - s->baseline;
    if (gap > 0) s->baseline += face_up ? gap : (gap + 3) / 4;
    s->up_cnt = 0;
}

/* face_up: the phone has been lying screen up for a while. Nobody holds it to the ear like that, and the level moves by
 * hundreds of counts between hand and table, so NEAR is neither started nor kept. */
static prox_change_t prox_step(prox_state_t* s, const prox_config_t* c, int raw, int face_up) {
    s->hist[s->hist_pos] = raw;
    s->hist_pos = (s->hist_pos + 1) % PROX_MEDIAN;
    if (s->hist_n < PROX_MEDIAN) s->hist_n++;
    int f = s->level = prox_median(s);
    prox_track_down(s);

    if (!s->settled || s->resuming) {
        if (s->resuming) {
            if (s->hist_n < PROX_MEDIAN) return PROX_NONE;
            s->resuming = 0;
            if (f <= s->baseline + c->far_delta) s->is_near = 0;
            return PROX_RESUMED;
        }
        /* Never start from a single reading: a low one would leave the trigger too close for the whole call. */
        if (f > s->baseline) s->baseline = f;
        s->settled = s->down_n >= PROX_SETTLE;
        if (s->started) return PROX_NONE;
        s->started = 1;
        return PROX_FAR_INIT;
    }

    if (!s->is_near) {
        prox_track_up(s, c, face_up);
        int need = c->near_debounce > PROX_MIN_NEAR_DEBOUNCE ? c->near_debounce : PROX_MIN_NEAR_DEBOUNCE;
        if (face_up || f < s->baseline + c->near_delta) { s->near_cnt = 0; return PROX_NONE; }
        if (++s->near_cnt < need) return PROX_NONE;
        prox_clear_counters(s);
        s->is_near = 1;
        s->peak = s->plateau_anchor = f;
        return PROX_NEAR_TRIGGER;
    }

    if (face_up) {
        prox_clear_counters(s);
        s->is_near = 0;
        s->baseline = f;
        return PROX_FAR_FACE_UP;
    }

    if (f > s->peak) s->peak = f;
    if (f <= s->baseline + c->far_delta) {
        if (++s->far_cnt >= c->far_debounce) {
            prox_clear_counters(s);
            s->is_near = 0;
            return PROX_FAR_NORMAL;
        }
    } else {
        s->far_cnt = 0;
    }

    int drop = (s->peak - s->baseline) * c->release_drop_pct / 100;
    if (drop < c->release_drop_min) drop = c->release_drop_min;
    if (f > s->peak - drop) { s->plateau_anchor = f; s->plateau_cnt = 0; return PROX_NONE; }
    if (abs(f - s->plateau_anchor) <= prox_tol(c->plateau_tol, c)) s->plateau_cnt++;
    else { s->plateau_anchor = f; s->plateau_cnt = 1; }
    if (s->plateau_cnt < c->plateau_samples) return PROX_NONE;
    prox_clear_counters(s);
    s->is_near = 0;
    s->baseline = f;
    return PROX_FAR_DROP;
}
