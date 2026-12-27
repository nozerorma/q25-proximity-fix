/* v1.0.0 decision, copied from its monitor loop, so the tests can show what changed. */
typedef struct { int init, is_near, baseline, peak, near_cnt, far_cnt, pa, pc, ua, uc; } old_state_t;
static int old_step(old_state_t* s, const prox_config_t* c, int raw) {
    if (!s->init) { s->init = 1; s->baseline = s->ua = raw; return 1; }
    if (!s->is_near) {
        if (raw < s->baseline) { s->baseline = s->ua = raw; s->uc = 0; }
        else if (abs(raw - s->ua) <= c->far_up_tol && raw < s->baseline + c->near_delta) {
            if (++s->uc >= c->far_up_samples) { s->baseline = raw; s->uc = 0; }
        } else { s->ua = raw; s->uc = 1; }
        if (raw < s->baseline + c->near_delta) { s->near_cnt = 0; return 0; }
        if (++s->near_cnt < c->near_debounce) return 0;
        s->is_near = 1; s->peak = s->pa = raw; s->near_cnt = s->far_cnt = s->pc = 0;
        return 1;
    }
    if (raw > s->peak) s->peak = raw;
    if (raw <= s->baseline + c->far_delta) {
        if (++s->far_cnt >= c->far_debounce) {
            s->is_near = s->far_cnt = s->near_cnt = s->pc = s->uc = 0;
            if (raw < s->baseline) s->baseline = raw;
            s->ua = raw; return 1;
        }
    } else s->far_cnt = 0;
    int d = (s->peak - s->baseline) * c->release_drop_pct / 100;
    if (d < c->release_drop_min) d = c->release_drop_min;
    if (raw > s->peak - d) { s->pa = raw; s->pc = 0; return 0; }
    if (abs(raw - s->pa) <= c->plateau_tol) s->pc++; else { s->pa = raw; s->pc = 1; }
    if (s->pc < c->plateau_samples) return 0;
    s->is_near = s->far_cnt = s->near_cnt = s->pc = s->uc = 0; s->baseline = s->ua = raw;
    return 1;
}
