/* Synthetic signals at 20 Hz. They show the rules do what they say, not that the thresholds suit a real ear. */
#include <stdio.h>
#include "../src/prox_logic.h"
#include "old_logic.h"

static const prox_config_t BAL = {500, 240, 2, 2, 320, 45, 80, 5, 40, 16};
static const prox_config_t DEF = {1250, 240, 2, 2, 320, 45, 80, 5, 40, 16}; /* module default */
static const prox_config_t USER = {1175, 1020, 2, 2, 1000, 60, 80, 5, 40, 16};
static int failures;

typedef struct { int v[2000]; int flat[2000]; int n; unsigned seed; } trace_t;
static void add(trace_t* t, int n, int level, int noise) {
    while (n--) {
        t->seed = t->seed * 1103515245u + 12345u;
        int r = (int)((t->seed >> 16) & 0x7fff);
        t->v[t->n++] = level + (noise ? r % (2 * noise + 1) - noise : 0);
    }
}
typedef struct { int nears, last, first; } result_t; /* NEAR count, final state, sample of first NEAR */

static result_t run_new(const trace_t* t, const prox_config_t* c, prox_state_t* s) {
    result_t r = {0, 0, -1};
    for (int i = 0; i < t->n; i++)
        if (prox_step(s, c, t->v[i], t->flat[i]) == PROX_NEAR_TRIGGER) { r.nears++; if (r.first < 0) r.first = i; }
    r.last = s->is_near;
    return r;
}
static result_t run_old(const trace_t* t, const prox_config_t* c) {
    old_state_t s = {0};
    result_t r = {0, 0, -1};
    for (int i = 0; i < t->n; i++)
        if (old_step(&s, c, t->v[i]) && s.is_near) { r.nears++; if (r.first < 0) r.first = i; }
    r.last = s.is_near;
    return r;
}
static void check(const char* name, const trace_t* t, const prox_config_t* c, int nears, int last) {
    prox_state_t s = {0};
    prox_start(&s, 0);
    result_t o = run_old(t, c), n = run_new(t, c, &s);
    int ok = n.nears == nears && n.last == last;
    failures += !ok;
    printf("%-4s %-46s old: %d NEAR, ends %-4s | new: %d NEAR, ends %s\n", ok ? "ok" : "FAIL", name,
           o.nears, o.last ? "NEAR" : "FAR", n.nears, n.last ? "NEAR" : "FAR");
}
#define T(var) static trace_t var; var.seed = 7

/* Real recording: "raw az" per line. Lying still, picked up (0.2 s dip), moved in the hand, back on the table. */
static void load(trace_t* t, const char* path, int use_accel) {
    FILE* f = fopen(path, "r");
    int raw, az, held = 0;
    t->n = 0;
    if (!f) { printf("FAIL cannot open %s\n", path); failures++; return; }
    while (t->n < 2000 && fscanf(f, "%d %d", &raw, &az) == 2) {
        held = az >= 7500 ? held + 1 : 0;
        t->v[t->n] = raw;
        t->flat[t->n++] = use_accel && held > 20;
    }
    fclose(f);
}

int main(int argc, char** argv) {
    const char* rec = argc > 1 ? argv[1] : "tests/pickup_stuck.txt";
    { T(t); load(&t, rec, 0); check("RECORDED pick up and put down, no accel", &t, &DEF, 0, 0); }
    { T(t); load(&t, rec, 1); check("RECORDED pick up and put down", &t, &DEF, 0, 0); }
    { T(t); t.n = 0; add(&t, 60, 2500, 3); add(&t, 100, 3300, 3);
      for (int i = 100; i < t.n; i++) t.flat[i] = 1;
      check("table level 800 above hand level, face up", &t, &BAL, 1, 0); }
    { T(t); t.n = 0; add(&t, 60, 4500, 3); add(&t, 40, 2500, 30); add(&t, 60, 4500, 60);
      check("sensor starts covered, away 2 s, ear", &t, &BAL, 1, 1); }
    const struct { const char* n; const prox_config_t* c; } cfgs[] = {{"module default", &DEF}, {"balanced", &BAL}, {"user", &USER}};
    for (int k = 0; k < 3; k++) {
        const prox_config_t* c = cfgs[k].c;
        int d = c->near_delta;
        printf("-- %s\n", cfgs[k].n);
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 100, 2500 + 2 * d, 60); add(&t, 60, 2500, 30);
          check("ear and away", &t, c, 1, 0); }
        { T(t); t.n = 0; add(&t, 1, 2500 - d, 0); add(&t, 200, 2500, 30);
          check("first reading too low", &t, c, 0, 0); }
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 1, 2500 - d, 0); add(&t, 200, 2500, 30);
          check("one low reading while still", &t, c, 0, 0); }
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 3, 2500 + 2 * d, 0); add(&t, 100, 2500, 30);
          check("150 ms reflection while moving", &t, c, 0, 0); }
        { T(t); t.n = 0; add(&t, 40, 2500, 0);
          for (int i = 0; i < 10; i++) { add(&t, 2, 2500 + d + 20, 0); add(&t, 2, 2500 + c->far_delta - 20, 0); }
          add(&t, 40, 2500, 0);
          check("wobble around the threshold", &t, c, 0, 0); }
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 100, 2500 + 4 * d, 60);
          add(&t, 200, 2500 + c->far_delta + 100, d / 5);
          check("away, level shifted up and noisy", &t, c, 1, 0); }
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 24, 2500 + d * 6 / 10, 20); add(&t, 60, 2500 + 2 * d, 60);
          check("pause half way, then ear", &t, c, 1, 1); }
        { T(t); t.n = 0; for (int i = 0; i < 30; i++) add(&t, 20, 2500 + i * d / 10, d / 12);
          check("slow drift up, noisy", &t, c, 0, 0); }
        { T(t); t.n = 0; add(&t, 60, 2500, 30); add(&t, 300, 2500 + 2 * d, d / 5);
          check("stays at the ear 15 s", &t, c, 1, 1); }

        /* Sensor off and on again at the ear: short pause keeps NEAR, long pause starts afresh as FAR. */
        for (int brief = 1; brief >= 0; brief--) {
            T(a); a.n = 0; add(&a, 60, 2500, 30); add(&a, 60, 2500 + 2 * d, 60);
            T(b); b.n = 0; add(&b, 60, 2500 + 2 * d, 60);
            prox_state_t s = {0};
            prox_start(&s, 0); run_new(&a, c, &s);
            prox_start(&s, brief); run_new(&b, c, &s);
            int ok = s.is_near == brief;
            failures += !ok;
            printf("%-4s restart at the ear, %s pause: ends %s\n", ok ? "ok" : "FAIL", brief ? "short" : "long",
                   s.is_near ? "NEAR" : "FAR");
        }
    }
    printf("%d failures\n", failures);
    return failures != 0;
}
