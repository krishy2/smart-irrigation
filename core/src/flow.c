/* Flow meter: rate, per-zone learning, leak / high-flow / no-flow alerts (engine.h). */
#include <string.h>

#include "irr/engine.h"

const char *irr_alert_name(irr_alert_t a)
{
    switch (a) {
    case IRR_ALERT_NO_FLOW: return "no_flow";
    case IRR_ALERT_LEAK: return "leak";
    case IRR_ALERT_HIGH_FLOW: return "high_flow";
    default: return "none";
    }
}

float irr_flow_expected(const irr_engine_t *e, const irr_zone_t *z)
{
    if (!z) return 0;
    if (z->flow_expected > 0) return z->flow_expected;
    return z->id >= 1 && z->id <= IRR_MAX_ZONES ? e->flow.learned[z->id - 1] : 0;
}

void irr_flow_clear(irr_engine_t *e)
{
    irr_flow_t *f = &e->flow;
    f->alert = IRR_ALERT_NONE;
    f->alert_zone = 0;
    f->alert_lpm = 0;
    f->lockout = false;
    f->cond = IRR_ALERT_NONE;
}

static void finish_run(irr_engine_t *e)
{
    irr_flow_t *f = &e->flow;
    float ppl = e->cfg->flow.pulses_per_l;
    if (!f->run_zone || f->run_alerted || f->run_secs < 30 || ppl <= 0 || f->run_zone > IRR_MAX_ZONES) return;
    float avg = (float)f->run_pulses / ppl / (float)f->run_secs * 60.0f;
    if (avg < 0.05f) return;
    float *l = &f->learned[f->run_zone - 1];
    *l = *l > 0 ? *l * 0.7f + avg * 0.3f : avg;
}

static void raise(irr_engine_t *e, irr_alert_t a, uint8_t zone, const irr_now_t *now)
{
    irr_flow_t *f = &e->flow;
    f->run_alerted = true;
    if (a >= f->alert) {
        f->alert = a;
        f->alert_zone = zone;
        f->alert_lpm = f->rate_lpm;
    }
    if (e->hooks.on_event) {
        irr_event_t x = { .type = IRR_EV_ALERT, .zone = zone, .program = e->cur.program,
                          .source = IRR_SRC_SCHEDULE, .alert = a, .lpm = f->rate_lpm };
        e->hooks.on_event(e->hooks.ctx, &x);
    }
    if (a == IRR_ALERT_HIGH_FLOW) {
        f->lockout = true;
        irr_engine_stop_all(e, now);    /* closes the master valve too */
    } else if (a == IRR_ALERT_LEAK) {
        irr_engine_stop_all(e, now);    /* nothing should run; make sure the master valve is closed */
    }
}

void irr_flow_tick(irr_engine_t *e, uint32_t pulses, const irr_now_t *now, uint8_t *zone, float *litres)
{
    const irr_flow_cfg_t *c = &e->cfg->flow;
    irr_flow_t *f = &e->flow;
    uint32_t mono = now->mono_s;
    *zone = 0;
    *litres = 0;
    if (!c->enabled || c->pulses_per_l <= 0) {
        f->rate_lpm = 0;
        f->wfill = 0;
        return;
    }
    float ppl = c->pulses_per_l;
    uint8_t rz = e->phase == IRR_PHASE_RUN ? e->cur.zone : 0;

    if (rz != f->run_zone) {            /* valve change: new measuring segment */
        finish_run(e);
        f->run_zone = rz;
        f->run_since = mono;
        f->run_pulses = 0;
        f->run_secs = 0;
        f->run_alerted = rz == 0 && f->alert == IRR_ALERT_LEAK;     /* one leak alert until cleared */
        f->wfill = 0;
        f->wpos = 0;
        f->cond = IRR_ALERT_NONE;
        if (!rz) f->calm_since = mono;
    }

    f->win[f->wpos] = (uint16_t)(pulses > 65535 ? 65535 : pulses);
    f->wpos = (uint8_t)((f->wpos + 1) % IRR_FLOW_WIN);
    if (f->wfill < IRR_FLOW_WIN) f->wfill++;
    uint32_t sum = 0;
    for (uint8_t i = 0; i < f->wfill; i++) sum += f->win[i];
    f->rate_lpm = (float)sum / ppl * 60.0f / (float)f->wfill;
    *litres = (float)pulses / ppl;
    f->total_l += *litres;
    *zone = rz;

    uint16_t settle = c->settle_s < 10 ? 10 : c->settle_s;
    if (mono - f->run_since < settle) return;

    irr_alert_t cond = IRR_ALERT_NONE;
    if (rz) {
        f->run_pulses += pulses;
        f->run_secs++;
        float exp = irr_flow_expected(e, irr_find_zone(e->cfg, rz));
        if (exp > 0 && c->high_pct && f->rate_lpm > exp * c->high_pct / 100.0f) {
            cond = IRR_ALERT_HIGH_FLOW;
        } else if (c->low_pct && exp > 0 && exp * ppl >= 5 && f->rate_lpm < exp * c->low_pct / 100.0f) {
            cond = IRR_ALERT_NO_FLOW;
        } else if (c->low_pct && exp <= 0 && ppl >= 1 && f->rate_lpm < 0.05f) {
            cond = IRR_ALERT_NO_FLOW;   /* not learned yet, but nothing flows at all */
        }
    } else if (c->leak_lpm > 0 && f->rate_lpm >= c->leak_lpm) {
        cond = IRR_ALERT_LEAK;
    }
    if (cond != f->cond) {
        f->cond = cond;
        f->cond_since = mono;
    }
    if (cond != IRR_ALERT_NONE && !f->run_alerted && mono - f->cond_since >= c->alert_s) {
        raise(e, cond, rz, now);
    }
}
