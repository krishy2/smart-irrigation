/* Host unit tests for the irrigation core. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irr/api.h"
#include "irr/forecast.h"
#include "irr/usage.h"
#include "irr/engine.h"
#include "irr/json.h"

static int failures, checks;

#define CHECK(c)                                                                 \
    do {                                                                         \
        checks++;                                                                \
        if (!(c)) {                                                              \
            failures++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                  \
        }                                                                        \
    } while (0)
#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        checks++;                                                                \
        long _a = (long)(a), _b = (long)(b);                                     \
        if (_a != _b) {                                                          \
            failures++;                                                          \
            printf("FAIL %s:%d: %s == %ld, expected %ld\n", __FILE__, __LINE__, #a, _a, _b); \
        }                                                                        \
    } while (0)

/* ---------------------------------------------------------------- fixtures */

static bool outputs[16];
static irr_event_t events[256];
static int n_events;

static void set_output(void *ctx, uint8_t o, bool on) { (void)ctx; outputs[o] = on; }
static void on_event(void *ctx, const irr_event_t *e) { (void)ctx; if (n_events < 256) events[n_events++] = *e; }

static const irr_hooks_t HOOKS = { set_output, on_event, NULL };

static void reset_io(void)
{
    memset(outputs, 0, sizeof(outputs));
    n_events = 0;
}

static int count_events(irr_event_type_t t)
{
    int n = 0;
    for (int i = 0; i < n_events; i++) n += events[i].type == t;
    return n;
}

static irr_now_t at(int32_t day, int h, int m, int s, uint32_t mono)
{
    irr_now_t n;
    irr_now_from_local(&n, day, (uint32_t)(h * 3600 + m * 60 + s), mono);
    return n;
}

/* Advance from `now` for `secs` seconds, ticking every second. */
static void run_for(irr_engine_t *e, irr_now_t *now, uint32_t secs)
{
    for (uint32_t i = 0; i < secs; i++) {
        now->mono_s++;
        now->sec_of_day++;
        if (now->sec_of_day >= 86400) {
            irr_now_from_local(now, now->day + 1, 0, now->mono_s);
        }
        irr_engine_tick(e, now);
    }
}

/* ---------------------------------------------------------------- tests */

static void test_calendar(void)
{
    CHECK_EQ(irr_days_from_civil(1970, 1, 1), 0);
    int32_t d = irr_days_from_civil(2026, 12, 12);
    uint16_t y; uint8_t m, md, wd;
    irr_civil_from_days(d, &y, &m, &md, &wd);
    CHECK_EQ(y, 2026); CHECK_EQ(m, 12); CHECK_EQ(md, 12);
    CHECK_EQ(wd, 6);   /* Saturday */
    irr_civil_from_days(irr_days_from_civil(2028, 2, 29), &y, &m, &md, &wd);
    CHECK_EQ(m, 2); CHECK_EQ(md, 29);
}

static void test_days(void)
{
    irr_program_t p;
    irr_program_defaults(&p, 1);
    p.n_steps = 1;
    p.steps[0].zone = 1; p.steps[0].duration_s = 60;

    p.days.weekday_mask = (1 << 1) | (1 << 3);   /* Mon, Wed */
    CHECK(irr_program_runs_on(&p, 0, 1, 5, 1));
    CHECK(!irr_program_runs_on(&p, 0, 1, 6, 2));

    p.days.mode = IRR_DAYS_INTERVAL;
    p.days.interval = 3;
    p.days.anchor_day = 100;
    CHECK(irr_program_runs_on(&p, 100, 1, 1, 0));
    CHECK(irr_program_runs_on(&p, 103, 1, 1, 0));
    CHECK(!irr_program_runs_on(&p, 104, 1, 1, 0));
    CHECK(irr_program_runs_on(&p, 97, 1, 1, 0));

    p.days.mode = IRR_DAYS_ODD;
    CHECK(irr_program_runs_on(&p, 0, 1, 1, 0));
    CHECK(!irr_program_runs_on(&p, 0, 1, 31, 0));
    CHECK(!irr_program_runs_on(&p, 0, 1, 2, 0));
    p.days.mode = IRR_DAYS_EVEN;
    CHECK(irr_program_runs_on(&p, 0, 1, 2, 0));

    p.season_from = 1101; p.season_to = 315;   /* wraps */
    CHECK(irr_program_in_season(&p, 12, 1));
    CHECK(irr_program_in_season(&p, 3, 15));
    CHECK(!irr_program_in_season(&p, 6, 1));

    irr_start_t s = { IRR_START_SUNRISE, -30 };
    irr_weather_t w = { .valid = true, .sunrise_min = 6 * 60 + 10 };
    CHECK_EQ(irr_start_minute(&s, &w), 5 * 60 + 40);
}

static void setup_cfg(irr_config_t *c)
{
    irr_config_defaults(c, 4);
    for (int i = 0; i < 4; i++) {      /* fixed lawn values, independent of the profile tables */
        c->zones[i].profile = false;
        irr_zone_defaults(&c->zones[i], IRR_ZONE_LAWN);
    }
    c->n_programs = 1;
    irr_program_t *p = &c->programs[0];
    irr_program_defaults(p, 1);
    p->starts[0].minute = 6 * 60;
    p->adjust = IRR_ADJUST_OFF;
    p->zone_delay_s = 0;
    p->n_steps = 2;
    p->steps[0] = (irr_step_t){ .zone = 1, .duration_s = 1200 };
    p->steps[1] = (irr_step_t){ .zone = 2, .duration_s = 1200 };
}

static void test_cycle_soak(void)
{
    irr_config_t c;
    setup_cfg(&c);       /* lawn: max_cycle 600, soak 1200 */
    irr_slot_t s[IRR_MAX_SLOTS];
    uint16_t f;
    uint16_t n = irr_plan_program(&c, &c.programs[0], NULL, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(n, 5);
    CHECK_EQ(s[0].zone, 1); CHECK_EQ(s[0].seconds, 600);
    CHECK_EQ(s[1].zone, 2); CHECK_EQ(s[1].seconds, 600);
    CHECK_EQ(s[2].zone, 0); CHECK_EQ(s[2].seconds, 600);
    CHECK_EQ(s[3].zone, 1); CHECK_EQ(s[3].seconds, 600);
    CHECK_EQ(s[4].zone, 2); CHECK_EQ(s[4].seconds, 600);
    CHECK_EQ(f, 100);

    /* uneven split: 1500 s with 600 max -> 3 cycles 500 */
    c.programs[0].n_steps = 1;
    c.programs[0].steps[0].duration_s = 1500;
    n = irr_plan_program(&c, &c.programs[0], NULL, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(n, 5);
    CHECK_EQ(s[0].seconds, 500); CHECK_EQ(s[1].zone, 0); CHECK_EQ(s[1].seconds, 1200);

    /* zone delay between zones, none at the end */
    irr_config_t d;
    setup_cfg(&d);
    d.zones[0].max_cycle_s = d.zones[1].max_cycle_s = 0;
    d.programs[0].zone_delay_s = 10;
    n = irr_plan_program(&d, &d.programs[0], NULL, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(n, 3);
    CHECK_EQ(s[1].zone, 0); CHECK_EQ(s[1].seconds, 10);
}

static void test_adjust(void)
{
    irr_config_t c;
    setup_cfg(&c);
    c.programs[0].adjust = IRR_ADJUST_PERCENT;
    irr_weather_t w = { .valid = true, .et0_today = 3.0f };
    CHECK(fabsf(irr_percent_factor(&c, &w) - 0.5f) < 0.001f);

    irr_slot_t s[IRR_MAX_SLOTS];
    uint16_t f;
    uint16_t n = irr_plan_program(&c, &c.programs[0], &w, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(f, 50);
    CHECK_EQ(n, 2);
    CHECK_EQ(s[0].seconds, 600);

    /* monthly adjust stacks */
    c.programs[0].monthly_pct[5] = 50;
    irr_plan_program(&c, &c.programs[0], &w, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(f, 25);

    /* expected rain reduces demand */
    w.rain_next24 = 5; w.rain_prob = 100;   /* effective 4 mm */
    CHECK(irr_percent_factor(&c, &w) == 0.0f);

    /* clamp */
    w.rain_next24 = 0; w.et0_today = 20;
    CHECK(fabsf(irr_percent_factor(&c, &w) - 2.0f) < 0.001f);

    /* water balance */
    irr_zone_t *z = &c.zones[0];   /* lawn taw 25, mad .5, 35 mm/h * .7 */
    CHECK_EQ(irr_bucket_runtime(z, 10, 0), 0);
    CHECK_EQ(irr_bucket_runtime(z, 20, 0), 2939);
    CHECK_EQ(irr_bucket_runtime(z, 20, 1800), 1800);
    float d = irr_bucket_daily(z, 10, 5, 0);   /* +4 */
    CHECK(fabsf(d - 14) < 0.01f);
    d = irr_bucket_daily(z, d, 5, 10);          /* +4 -8 */
    CHECK(fabsf(d - 10) < 0.01f);
    d = irr_bucket_watered(z, 20, 3600);
    CHECK(d == 0);

    c.programs[0].adjust = IRR_ADJUST_WATER_BALANCE;
    float def[IRR_MAX_ZONES] = { 20, 5 };
    n = irr_plan_program(&c, &c.programs[0], &w, def, 6, true, s, IRR_MAX_SLOTS, &f);
    /* zone 1 waters (capped 1200 -> 2 cycles), zone 2 below threshold */
    CHECK_EQ(n, 3);
    CHECK_EQ(s[0].zone, 1);
    CHECK_EQ(s[2].zone, 1);
}

static void test_skip_rules(void)
{
    irr_config_t c;
    irr_config_defaults(&c, 4);
    irr_weather_t w = { .valid = true, .tmin_today = 10, .rain_next24 = 6, .rain_prob = 70 };
    irr_sensors_t s = { 0 };
    CHECK_EQ(irr_check_skip(&c.skip, &w, &s), IRR_SKIP_RAIN_FORECAST);
    w.rain_prob = 30;
    CHECK_EQ(irr_check_skip(&c.skip, &w, &s), IRR_SKIP_NONE);
    s.rain_sensor_wet = true;
    CHECK_EQ(irr_check_skip(&c.skip, &w, &s), IRR_SKIP_RAIN_SENSOR);
    s.rain_sensor_wet = false;
    w.tmin_today = 1;
    CHECK_EQ(irr_check_skip(&c.skip, &w, &s), IRR_SKIP_FREEZE);
}

static void test_engine_schedule(void)
{
    irr_config_t c;
    setup_cfg(&c);
    c.zones[0].max_cycle_s = c.zones[1].max_cycle_s = 0;
    c.programs[0].steps[0].duration_s = 300;
    c.programs[0].steps[1].duration_s = 300;
    c.programs[0].zone_delay_s = 5;
    c.master.enabled = true;
    c.master.output = 4;
    c.master.lead_s = 2;
    c.master.lag_s = 5;
    c.zones[2].use_master = c.zones[3].use_master = true;
    CHECK(irr_config_validate(&c, 8) == NULL);

    reset_io();
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    int32_t day = irr_days_from_civil(2026, 12, 14);   /* Monday */
    irr_now_t now = at(day, 5, 59, 58, 1000);
    irr_engine_tick(&e, &now);
    CHECK(!outputs[4]);

    run_for(&e, &now, 2);                 /* 06:00:00 */
    CHECK(outputs[4]);                    /* master lead */
    CHECK(!outputs[0]);
    CHECK_EQ(count_events(IRR_EV_PROGRAM_START), 1);

    run_for(&e, &now, 2);                 /* +2 */
    CHECK(outputs[0]);
    irr_status_t st;
    irr_engine_status(&e, &now, &st);
    CHECK_EQ(st.zone, 1);
    CHECK_EQ(st.zone_remaining, 300);

    run_for(&e, &now, 300);               /* +302 */
    CHECK(!outputs[0]);
    CHECK(outputs[4]);                    /* master held through zone delay */
    run_for(&e, &now, 5);                 /* +307 */
    CHECK(outputs[1]);
    CHECK(outputs[4]);
    run_for(&e, &now, 300);               /* +607 */
    CHECK(!outputs[1]);
    CHECK(outputs[4]);
    CHECK_EQ(count_events(IRR_EV_PROGRAM_END), 1);
    run_for(&e, &now, 5);                 /* +612 lag */
    CHECK(!outputs[4]);
    CHECK_EQ(count_events(IRR_EV_ZONE_START), 2);
    CHECK_EQ(count_events(IRR_EV_ZONE_STOP), 2);

    /* no double trigger the same day */
    run_for(&e, &now, 3600);
    CHECK_EQ(count_events(IRR_EV_PROGRAM_START), 1);

    /* next run is tomorrow 06:00 */
    int32_t nd; uint16_t nm; uint8_t np;
    CHECK(irr_engine_next_run(&e, &now, &nd, &nm, &np));
    CHECK_EQ(nd, day + 1); CHECK_EQ(nm, 360); CHECK_EQ(np, 1);

    /* rain delay pushes next run */
    irr_engine_set_rain_delay(&e, 2, &now);
    CHECK(irr_engine_next_run(&e, &now, &nd, &nm, &np));
    CHECK_EQ(nd, day + 2);
}

static void test_engine_skip_and_manual(void)
{
    irr_config_t c;
    setup_cfg(&c);
    reset_io();
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    int32_t day = irr_days_from_civil(2026, 12, 14);
    irr_weather_t w = { .valid = true, .tmin_today = 12, .et0_today = 5, .rain_next24 = 12, .rain_prob = 90 };
    irr_engine_set_weather(&e, &w, day);
    irr_now_t now = at(day, 5, 59, 59, 50);
    irr_engine_tick(&e, &now);
    run_for(&e, &now, 2);
    CHECK_EQ(count_events(IRR_EV_SKIP), 1);
    CHECK_EQ(events[n_events - 1].skip, IRR_SKIP_RAIN_FORECAST);
    CHECK_EQ(count_events(IRR_EV_PROGRAM_START), 0);

    /* manual zone run, capped by max runtime */
    c.max_zone_runtime_s = 600;
    CHECK_EQ(irr_engine_run_zone(&e, 3, 9999, IRR_SRC_MANUAL, &now), 0);
    CHECK(outputs[2]);
    run_for(&e, &now, 599);
    CHECK(outputs[2]);
    run_for(&e, &now, 1);
    CHECK(!outputs[2]);

    /* manual program run ignores skip rules, stop all clears */
    CHECK_EQ(irr_engine_run_program(&e, 1, IRR_SRC_REMOTE, false, &now), 0);
    CHECK(outputs[0]);
    irr_status_t st;
    irr_engine_status(&e, &now, &st);
    CHECK_EQ(st.queue_remaining, 1200);   /* steps clamped to max runtime 600 */
    irr_engine_stop_all(&e, &now);
    CHECK(!outputs[0]);
    irr_engine_status(&e, &now, &st);
    CHECK_EQ(st.zone, 0);
    CHECK_EQ(st.queue_remaining, 0);
    CHECK_EQ(count_events(IRR_EV_PROGRAM_END), 1);

    /* mode off skips schedule */
    irr_engine_set_mode(&e, IRR_MODE_OFF, &now);
    w.rain_next24 = 0;
    irr_engine_set_weather(&e, &w, day + 1);
    run_for(&e, &now, 86400);
    CHECK_EQ(events[n_events - 1].skip, IRR_SKIP_MODE_OFF);
}

static void test_water_balance_rollover(void)
{
    irr_config_t c;
    setup_cfg(&c);
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    float d0 = e.deficit[0];
    irr_weather_t w = { .valid = true, .et0_yesterday = 5, .tmin_today = 10 };
    int32_t day = 20000;
    irr_engine_set_weather(&e, &w, day);
    irr_now_t now = at(day, 1, 0, 0, 1);
    irr_engine_tick(&e, &now);     /* first: only records the day */
    CHECK(fabsf(e.deficit[0] - d0) < 0.001f);
    irr_engine_set_weather(&e, &w, day + 1);
    irr_engine_tick(&e, &now);
    CHECK(fabsf(e.deficit[0] - (d0 + 4)) < 0.001f);
    irr_engine_tick(&e, &now);     /* idempotent */
    CHECK(fabsf(e.deficit[0] - (d0 + 4)) < 0.001f);
}

static void test_json(void)
{
    irr_config_t c, d;
    setup_cfg(&c);
    c.programs[0].season_from = 301;
    c.programs[0].season_to = 1031;
    c.programs[0].days.mode = IRR_DAYS_INTERVAL;
    c.programs[0].days.anchor_day = irr_days_from_civil(2026, 12, 1);
    c.programs[0].starts[1] = (irr_start_t){ IRR_START_SUNSET, 15 };
    c.programs[0].n_starts = 2;
    snprintf(c.zones[1].name, sizeof(c.zones[1].name), "Front lawn");
    c.zones[2].type = IRR_ZONE_DRIP;

    cJSON *j = irr_json_config(&c);
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);

    irr_config_defaults(&d, 1);
    cJSON *p = cJSON_Parse(txt);
    CHECK(irr_json_parse_config(p, &d) == NULL);
    cJSON_Delete(p);
    CHECK_EQ(d.n_zones, 4);
    CHECK(strcmp(d.zones[1].name, "Front lawn") == 0);
    CHECK_EQ(d.zones[2].type, IRR_ZONE_DRIP);
    CHECK_EQ(d.n_programs, 1);
    CHECK_EQ(d.programs[0].n_starts, 2);
    CHECK_EQ(d.programs[0].starts[1].type, IRR_START_SUNSET);
    CHECK_EQ(d.programs[0].starts[1].minute, 15);
    CHECK_EQ(d.programs[0].season_to, 1031);
    CHECK_EQ(d.programs[0].days.anchor_day, c.programs[0].days.anchor_day);
    CHECK_EQ(d.programs[0].steps[1].duration_s, 1200);
    CHECK(irr_config_validate(&d, 8) == NULL);
    free(txt);

    /* bad input */
    irr_program_t prog;
    irr_program_defaults(&prog, 1);
    cJSON *bad = cJSON_Parse("{\"adjust\":\"magic\"}");
    CHECK(irr_json_parse_program(bad, &prog) != NULL);
    cJSON_Delete(bad);
}

static void test_validate(void)
{
    irr_config_t c;
    setup_cfg(&c);
    CHECK(irr_config_validate(&c, 4) == NULL);
    CHECK(irr_config_validate(&c, 3) != NULL);       /* zone 4 output 3 */
    c.programs[0].steps[0].zone = 9;
    CHECK(irr_config_validate(&c, 8) != NULL);
}

static void test_dormancy(void)
{
    irr_config_t c;
    setup_cfg(&c);
    reset_io();
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    int32_t day = irr_days_from_civil(2026, 11, 20);
    irr_weather_t w = { .valid = true, .tmin_today = 8, .et0_today = 2, .has_week = true,
                        .tmax_mean7 = 14, .et0_mean7 = 2 };
    irr_engine_set_weather(&e, &w, day);
    irr_now_t now = at(day, 5, 59, 59, 50);
    irr_engine_tick(&e, &now);
    CHECK(e.dormant);                        /* 14 C < 15 C */
    run_for(&e, &now, 2);
    CHECK_EQ(count_events(IRR_EV_SKIP), 1);
    CHECK_EQ(events[n_events - 1].skip, IRR_SKIP_DORMANT);
    int32_t nd; uint16_t nm; uint8_t np;
    CHECK(!irr_engine_next_run(&e, &now, &nd, &nm, &np));

    /* inside the hysteresis band: stays dormant */
    w.tmax_mean7 = 16;
    irr_engine_set_weather(&e, &w, day + 1);
    irr_engine_tick(&e, &now);
    CHECK(e.dormant);
    CHECK_EQ(e.resume_count, 0);
    /* warm (>= 18 C) for 3 days resumes; a cold day in between resets the count */
    w.tmax_mean7 = 19;
    irr_engine_set_weather(&e, &w, day + 2); irr_engine_tick(&e, &now);
    irr_engine_set_weather(&e, &w, day + 3); irr_engine_tick(&e, &now);
    CHECK_EQ(e.resume_count, 2);
    irr_engine_tick(&e, &now);               /* same day: no double count */
    CHECK_EQ(e.resume_count, 2);
    w.tmax_mean7 = 17;
    irr_engine_set_weather(&e, &w, day + 4); irr_engine_tick(&e, &now);
    CHECK_EQ(e.resume_count, 0);
    w.tmax_mean7 = 19;
    for (int i = 5; i < 8; i++) { irr_engine_set_weather(&e, &w, day + i); irr_engine_tick(&e, &now); }
    CHECK(!e.dormant);

    /* low ET0 alone also triggers */
    w.et0_mean7 = 0.6f;
    irr_engine_set_weather(&e, &w, day + 8); irr_engine_tick(&e, &now);
    CHECK(e.dormant);

    /* mode off: never dormant */
    c.dormancy.mode = IRR_DORMANT_OFF;
    irr_engine_tick(&e, &now);
    CHECK(!e.dormant);

    /* date window, northern and southern hemisphere */
    c.dormancy.mode = IRR_DORMANT_DATES;
    c.dormancy.from = 1101;
    c.dormancy.to = 228;
    irr_now_t jan = at(irr_days_from_civil(2027, 1, 15), 12, 0, 0, 100);
    irr_now_t jul = at(irr_days_from_civil(2027, 7, 15), 12, 0, 0, 100);
    irr_engine_tick(&e, &jan);
    CHECK(e.dormant);
    irr_engine_tick(&e, &jul);
    CHECK(!e.dormant);
    irr_engine_set_latitude(&e, -33.9);
    irr_engine_tick(&e, &jan);
    CHECK(!e.dormant);
    irr_engine_tick(&e, &jul);
    CHECK(e.dormant);
    CHECK(irr_date_in_window(1101, 228, 12, 31));
    CHECK(!irr_date_in_window(1101, 228, 3, 1));
    CHECK(irr_date_in_window(301, 1031, 6, 1));

    /* json round trip + validation */
    cJSON *j = irr_json_config(&c);
    irr_config_t d;
    setup_cfg(&d);
    CHECK(irr_json_parse_config(j, &d) == NULL);
    cJSON_Delete(j);
    CHECK_EQ(d.dormancy.mode, IRR_DORMANT_DATES);
    CHECK_EQ(d.dormancy.from, 1101);
    CHECK_EQ(d.dormancy.to, 228);
    d.dormancy.mode = IRR_DORMANT_CLIMATE;
    d.dormancy.resume_days = 0;
    CHECK(irr_config_validate(&d, 4) != NULL);
}

/* ------------------------------------------------------------ MQTT command API */

static irr_config_t api_cfg, api_scratch;
static irr_engine_t api_eng;
static irr_location_t api_loc;
static uint16_t api_mdm = 10;
static irr_ext_rain_t api_rain;

static int api(irr_api_ctx_t *c, const char *sub, const char *payload, irr_api_result_t *r)
{
    return irr_api_handle(c, sub, payload, r);
}

static void test_api(void)
{
    setup_cfg(&api_cfg);
    reset_io();
    irr_engine_init(&api_eng, &api_cfg, &HOOKS);
    irr_now_t now = at(irr_days_from_civil(2026, 12, 12), 10, 0, 0, 1000);
    irr_api_ctx_t c = { &api_cfg, &api_scratch, &api_eng, &api_loc, &api_mdm, &api_rain, 4, &now };
    irr_api_result_t r;

    /* live: zone on with default duration, plain payloads */
    int f = api(&c, "zone/2", "{\"action\":\"on\"}", &r);
    CHECK(f & IRR_API_STATE);
    CHECK(outputs[1]);
    irr_status_t st;
    irr_engine_status(&api_eng, &now, &st);
    CHECK_EQ(st.zone_remaining, 600);
    api(&c, "zone/2", "OFF", &r);
    CHECK(!outputs[1]);
    api(&c, "zone/3", "5", &r);                 /* minutes */
    irr_engine_status(&api_eng, &now, &st);
    CHECK_EQ(st.zone, 3);
    CHECK_EQ(st.zone_remaining, 300);
    api(&c, "stop_all", "{}", &r);
    CHECK(!outputs[2]);
    f = api(&c, "mode", "{\"mode\":\"off\"}", &r);
    CHECK(f & IRR_API_RUNTIME);
    CHECK_EQ(api_eng.mode, IRR_MODE_OFF);
    api(&c, "mode", "{\"mode\":\"auto\"}", &r);
    api(&c, "rain_delay", "{\"days\":2}", &r);
    CHECK_EQ(api_eng.rain_delay_until, now.day + 2);
    api(&c, "sensor/rain", "{\"wet\":true,\"ttl\":60}", &r);
    CHECK(irr_ext_rain_active(&api_rain, now.mono_s + 59));
    CHECK(!irr_ext_rain_active(&api_rain, now.mono_s + 60));
    CHECK(api(&c, "weather/refresh", "{}", &r) & IRR_API_WEATHER);

    /* config: partial program merge with req echo */
    f = api(&c, "config/program/1", "{\"req\":\"c4-1\",\"name\":\"Morning\",\"steps\":[{\"zone\":2,\"duration\":300}]}", &r);
    CHECK(r.ok);
    CHECK(f & IRR_API_CONFIG);
    CHECK(f & IRR_API_RESULT);
    CHECK(strcmp(r.req, "c4-1") == 0);
    CHECK(strcmp(r.target, "program/1") == 0);
    CHECK(strcmp(api_cfg.programs[0].name, "Morning") == 0);
    CHECK_EQ(api_cfg.programs[0].n_steps, 1);
    CHECK_EQ(api_cfg.programs[0].n_starts, 1);   /* untouched */

    /* invalid change rejected, config unchanged */
    api(&c, "config/program/1", "{\"steps\":[{\"zone\":9,\"duration\":300}]}", &r);
    CHECK(!r.ok);
    CHECK(r.error != NULL);
    CHECK_EQ(api_cfg.programs[0].steps[0].zone, 2);
    cJSON *rj = irr_api_result_json(&r, 5);
    CHECK(cJSON_GetObjectItem(rj, "error") != NULL);
    cJSON_Delete(rj);

    /* create + delete */
    api(&c, "config/program/5", "{\"name\":\"Drip\",\"starts\":[{\"type\":\"sunset\",\"minute\":-30}],\"steps\":[{\"zone\":4,\"duration\":900}]}", &r);
    CHECK(r.ok);
    CHECK_EQ(api_cfg.n_programs, 2);
    CHECK(irr_find_program(&api_cfg, 5) != NULL);
    api(&c, "config/program/5", "{\"delete\":true}", &r);
    CHECK(r.ok);
    CHECK_EQ(r.deleted_program, 5);
    CHECK_EQ(api_cfg.n_programs, 1);
    api(&c, "config/program/5", "{\"delete\":true}", &r);
    CHECK(!r.ok);

    /* program edit does not stop running watering; output change does */
    api(&c, "zone/1", "{\"action\":\"on\",\"duration\":60}", &r);
    CHECK(outputs[0]);
    api(&c, "config/program/1", "{\"zone_delay\":5}", &r);
    CHECK(r.ok);
    CHECK(outputs[0]);
    api(&c, "config/zone/1", "{\"name\":\"Lawn\"}", &r);
    CHECK(r.ok);
    CHECK(outputs[0]);
    CHECK(strcmp(api_cfg.zones[0].name, "Lawn") == 0);
    api(&c, "config/zone/9", "{\"name\":\"x\"}", &r);
    CHECK(!r.ok);

    /* zones list replace: count limited by outputs */
    api(&c, "config/zones", "[{},{},{},{},{}]", &r);
    CHECK(!r.ok);
    api(&c, "config/zones", "[{\"name\":\"A\",\"output\":1},{\"name\":\"B\",\"output\":0},{\"output\":2},{\"output\":3}]", &r);
    CHECK(r.ok);
    CHECK(!outputs[0]);                         /* stopped */
    CHECK_EQ(api_cfg.zones[0].output, 1);
    CHECK_EQ(api_cfg.zones[1].id, 2);

    /* system + dormancy + manual default */
    f = api(&c, "config/system", "{\"manual_default_min\":15,\"max_zone_runtime\":3600,\"dormancy\":{\"mode\":\"climate\",\"tmax_c\":12},\"zones\":[]}", &r);
    CHECK(r.ok);
    CHECK(f & IRR_API_SETTINGS);
    CHECK_EQ(api_mdm, 15);
    CHECK_EQ(api_cfg.max_zone_runtime_s, 3600);
    CHECK(fabsf(api_cfg.dormancy.tmax_c - 12) < 0.01f);
    CHECK_EQ(api_cfg.n_zones, 4);               /* zones ignored in system */
    api(&c, "config/system", "{\"max_zone_runtime\":10}", &r);
    CHECK(!r.ok);
    cJSON *sj = irr_json_system(&api_cfg, api_mdm);
    CHECK(cJSON_GetObjectItem(sj, "dormancy") != NULL);
    CHECK(cJSON_GetObjectItem(sj, "zones") == NULL);
    cJSON_Delete(sj);

    /* location */
    f = api(&c, "config/location", "{\"lat\":32.89,\"lon\":13.19,\"location_name\":\"Tripoli\"}", &r);
    CHECK(r.ok);
    CHECK(f & IRR_API_WEATHER);
    CHECK(fabs(api_loc.lat - 32.89) < 1e-6);
    api(&c, "config/location", "{\"lat\":99}", &r);
    CHECK(!r.ok);
    CHECK(fabs(api_loc.lat - 32.89) < 1e-6);

    CHECK(api(&c, "config/get", "{}", &r) & IRR_API_REPUBLISH);
    api(&c, "config/bogus", "{}", &r);
    CHECK(!r.ok);
    api(&c, "config/program/1", "not json", &r);
    CHECK(!r.ok);
}

/* Sparse output numbering (ESP32 zone extenders): firmware hook replaces `output < n_outputs`. */
static bool ext_valid(uint8_t out) { return out < 8 || (out >= 16 && out < 20); }

static void test_output_hook(void)
{
    irr_config_t c;
    irr_config_defaults(&c, 4);
    c.zones[3].output = 17;
    CHECK(irr_config_validate(&c, 8) != NULL);      /* no hook: out of range */
    irr_output_valid = ext_valid;
    CHECK(irr_config_validate(&c, 8) == NULL);
    c.zones[3].output = 21;
    CHECK(irr_config_validate(&c, 8) != NULL);
    c.zones[3].output = 3;
    c.master.enabled = true;
    c.master.output = 18;
    CHECK(irr_config_validate(&c, 8) == NULL);      /* master valve on an extender output */
    c.master.output = 12;
    CHECK(irr_config_validate(&c, 8) != NULL);
    irr_output_valid = NULL;
}


/* ---------------------------------------------------------------- new: profiles, budget, flow, forecast, usage */

static void test_profile(void)
{
    irr_zone_t z;
    memset(&z, 0, sizeof(z));
    z.soil = IRR_SOIL_LOAM;
    z.profile = true;
    irr_zone_defaults(&z, IRR_ZONE_LAWN);      /* spray 35 mm/h on loam (12 mm/h) */
    CHECK(fabsf(z.kc - 0.8f) < 0.001f);
    CHECK_EQ((int)z.taw, 26);                  /* 170 mm/m x 0.15 m */
    CHECK_EQ(z.max_cycle_s, 420);              /* 3 mm / 23 mm/h = 7.8 min -> 7 min */
    CHECK_EQ(z.min_soak_s, 840);               /* 420 s x (35/12 - 1) */
    z.soil = IRR_SOIL_CLAY;
    z.slope = IRR_SLOPE_STEEP;                 /* intake 5 x 0.4 = 2 mm/h */
    irr_zone_apply_profile(&z);
    CHECK_EQ(z.max_cycle_s, 300);              /* 3/33 h = 5.4 min -> 5 min */
    CHECK_EQ(z.min_soak_s, 4980);              /* 300 x 16.5 = 4950, rounded up to a minute */
    z.soil = IRR_SOIL_LOAM;
    z.slope = IRR_SLOPE_FLAT;
    irr_zone_defaults(&z, IRR_ZONE_DRIP);      /* 5 mm/h < intake: no cycle/soak */
    CHECK_EQ(z.max_cycle_s, 0);
    z.soil = IRR_SOIL_SAND;
    irr_zone_apply_profile(&z);
    CHECK_EQ(z.max_cycle_s, 0);
    CHECK(fabsf(z.mad - 0.4f) < 0.001f);

    /* JSON: profile wins over explicit values; off keeps them */
    irr_zone_t y = z;
    cJSON *j = cJSON_Parse("{\"type\":\"lawn\",\"soil\":\"clay\",\"slope\":\"flat\",\"profile\":true,\"taw\":99,\"max_cycle\":1}");
    CHECK(irr_json_parse_zone(j, &y) == NULL);
    CHECK_EQ(y.max_cycle_s, 360);
    CHECK((int)y.taw == 26);
    cJSON_Delete(j);
    j = cJSON_Parse("{\"profile\":false,\"taw\":99,\"max_cycle\":120}");
    CHECK(irr_json_parse_zone(j, &y) == NULL);
    CHECK_EQ(y.max_cycle_s, 120);
    CHECK((int)y.taw == 99);
    cJSON_Delete(j);
    j = cJSON_Parse("{\"soil\":\"mud\"}");
    CHECK(irr_json_parse_zone(j, &y) != NULL);
    cJSON_Delete(j);
}

static void test_budget(void)
{
    irr_config_t c;
    setup_cfg(&c);
    c.zones[0].max_cycle_s = c.zones[1].max_cycle_s = 0;
    c.budget_pct = 80;
    irr_slot_t s[IRR_MAX_SLOTS];
    uint16_t f;
    uint16_t n = irr_plan_program(&c, &c.programs[0], NULL, NULL, 6, true, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(n, 2);
    CHECK_EQ(f, 80);
    CHECK_EQ(s[0].seconds, 960);
    /* manual "as programmed" ignores the budget */
    irr_plan_program(&c, &c.programs[0], NULL, NULL, 6, false, s, IRR_MAX_SLOTS, &f);
    CHECK_EQ(s[0].seconds, 1200);
    c.budget_pct = 5;
    CHECK(irr_config_validate(&c, 4) != NULL);
    /* MQTT command */
    irr_config_t scratch;
    irr_engine_t e;
    c.budget_pct = 100;
    irr_engine_init(&e, &c, NULL);
    irr_now_t now = at(20000, 12, 0, 0, 10);
    uint16_t mdm = 10;
    irr_api_ctx_t ctx = { .cfg = &c, .scratch = &scratch, .engine = &e, .manual_default_min = &mdm, .n_outputs = 4, .now = &now };
    irr_api_result_t r;
    irr_api_handle(&ctx, "budget", "{\"pct\":120}", &r);
    CHECK_EQ(c.budget_pct, 120);
    CHECK(r.flags & IRR_API_CONFIG);
    irr_api_handle(&ctx, "budget", "300", &r);
    CHECK_EQ(c.budget_pct, 120);
}

static void test_flow(void)
{
    irr_config_t c;
    setup_cfg(&c);
    c.zones[0].max_cycle_s = c.zones[1].max_cycle_s = 0;
    c.flow.enabled = true;
    c.flow.pulses_per_l = 60;          /* 1 pulse/s = 1 l/min */
    c.flow.settle_s = 20;
    c.flow.alert_s = 10;
    c.master.enabled = true;
    c.master.output = 3;
    c.n_zones = 3;
    reset_io();
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    uint32_t mono = 100;
    uint8_t zone;
    float l;
    irr_now_t now;
#define FLOW_SECS(nsec, pps) for (int _i = 0; _i < (nsec); _i++) { now = at(20000, 12, 0, 0, ++mono); \
        irr_engine_tick(&e, &now); irr_flow_tick(&e, (pps), &now, &zone, &l); }

    /* learn zone 1 at 20 l/min */
    now = at(20000, 12, 0, 0, mono);
    irr_engine_run_zone(&e, 1, 340, IRR_SRC_MANUAL, &now);
    FLOW_SECS(200, 20);
    CHECK_EQ(zone, 1);
    CHECK(fabsf(e.flow.rate_lpm - 20) < 0.01f);
    FLOW_SECS(150, 20);
    CHECK(fabsf(e.flow.learned[0] - 20) < 0.01f);
    CHECK_EQ(count_events(IRR_EV_ALERT), 0);

    /* broken pipe: 2x the learned flow -> everything stops, scheduled runs skipped */
    irr_engine_run_zone(&e, 1, 600, IRR_SRC_MANUAL, &now);
    FLOW_SECS(40, 40);
    CHECK_EQ(count_events(IRR_EV_ALERT), 1);
    CHECK_EQ(e.flow.alert, IRR_ALERT_HIGH_FLOW);
    CHECK(e.flow.lockout);
    CHECK_EQ(e.phase, IRR_PHASE_IDLE);
    CHECK(!outputs[0] && !outputs[3]);
    irr_api_result_t r;
    irr_config_t scratch;
    uint16_t mdm = 10;
    irr_api_ctx_t ctx = { .cfg = &c, .scratch = &scratch, .engine = &e, .manual_default_min = &mdm, .n_outputs = 4, .now = &now };
    irr_api_handle(&ctx, "alert/clear", "", &r);
    CHECK(!e.flow.lockout);
    CHECK_EQ(e.flow.alert, IRR_ALERT_NONE);

    /* leak: flow with nothing running */
    n_events = 0;
    FLOW_SECS(60, 1);
    CHECK_EQ(count_events(IRR_EV_ALERT), 1);
    CHECK_EQ(e.flow.alert, IRR_ALERT_LEAK);
    FLOW_SECS(60, 1);
    CHECK_EQ(count_events(IRR_EV_ALERT), 1);       /* once until cleared */
    irr_flow_clear(&e);

    /* no flow on a learned zone */
    n_events = 0;
    irr_engine_run_zone(&e, 1, 300, IRR_SRC_MANUAL, &now);
    FLOW_SECS(60, 0);
    CHECK_EQ(count_events(IRR_EV_ALERT), 1);
    CHECK_EQ(e.flow.alert, IRR_ALERT_NO_FLOW);
    CHECK_EQ(e.phase, IRR_PHASE_RUN);              /* alert only */
    CHECK(fabsf(e.flow.learned[0] - 20) < 0.01f);  /* alerted runs are not learned */
#undef FLOW_SECS
}

static void test_forecast(void)
{
    /* Open-Meteo shaped response: 14 days from 2026-06-01 */
    cJSON *j = cJSON_CreateObject();
    cJSON *d = cJSON_AddObjectToObject(j, "daily");
    cJSON *t = cJSON_AddArrayToObject(d, "time");
    const char *keys[] = { "et0_fao_evapotranspiration", "precipitation_sum", "precipitation_probability_max",
                           "temperature_2m_min", "temperature_2m_max", "wind_speed_10m_max" };
    cJSON *a[6];
    for (int k = 0; k < 6; k++) a[k] = cJSON_AddArrayToObject(d, keys[k]);
    cJSON *sr = cJSON_AddArrayToObject(d, "sunrise");
    for (int i = 0; i < 14; i++) {
        char b[32];
        snprintf(b, sizeof(b), "2026-06-%02d", i + 1);
        cJSON_AddItemToArray(t, cJSON_CreateString(b));
        for (int k = 0; k < 6; k++) cJSON_AddItemToArray(a[k], k == 2 && i < 7 ? cJSON_CreateNull() : cJSON_CreateNumber(i + k));
        snprintf(b, sizeof(b), "2026-06-%02dT05:%02d", i + 1, i);
        cJSON_AddItemToArray(sr, cJSON_CreateString(b));
    }
    irr_forecast_t fc;
    CHECK(irr_forecast_parse(j, &fc) == NULL);
    cJSON_Delete(j);
    int32_t d0 = irr_days_from_civil(2026, 6, 1);
    CHECK_EQ(fc.day0, d0);
    CHECK_EQ(fc.n, 14);
    irr_weather_t w;
    CHECK(irr_forecast_weather(&fc, d0 + 7, &w));
    CHECK(fabsf(w.et0_today - 7) < 0.01f);
    CHECK(fabsf(w.et0_yesterday - 6) < 0.01f);
    CHECK(fabsf(w.rain_yesterday - 7) < 0.01f);
    CHECK_EQ(w.rain_prob, 9);
    CHECK_EQ(w.sunrise_min, 5 * 60 + 7);
    CHECK(w.has_week);
    CHECK(fabsf(w.tmax_mean7 - 8) < 0.01f);      /* tmax = i+4, days 1..7 */
    CHECK_EQ(irr_forecast_days_left(&fc, d0 + 7), 6);
    /* offline for 6 days: still covered */
    CHECK(irr_forecast_weather(&fc, d0 + 13, &w));
    CHECK(fabsf(w.et0_today - 13) < 0.01f);
    CHECK(!irr_forecast_weather(&fc, d0 + 14, &w));
    CHECK(!w.valid);
    CHECK(!irr_forecast_weather(&fc, d0, &w));   /* no yesterday */
    /* persistence round trip */
    cJSON *p = irr_forecast_to_json(&fc);
    irr_forecast_t fc2;
    CHECK(irr_forecast_from_json(p, &fc2));
    cJSON_Delete(p);
    CHECK(irr_forecast_weather(&fc2, d0 + 9, &w));
    CHECK(fabsf(w.et0_today - 9) < 0.01f);
    CHECK_EQ(w.sunrise_min, 5 * 60 + 9);
}

static void test_usage(void)
{
    static irr_usage_t u;
    irr_usage_clear(&u);
    int32_t d0 = irr_days_from_civil(2026, 5, 30);
    irr_usage_add(&u, d0, 1, 600, 120, true);
    irr_usage_add(&u, d0, 0, 0, 3, true);
    irr_usage_add(&u, d0 + 2, 2, 300, 0, false);   /* 2026-06-01 */
    irr_usage_add(&u, d0 + 2, 2, 300, 0, false);
    irr_usage_add(&u, d0 + 1, 1, 60, 10, false);   /* out of order */
    CHECK_EQ(u.n_days, 3);
    CHECK_EQ(u.days[0].key, d0 + 2);
    CHECK_EQ(u.days[0].secs[1], 600);
    CHECK_EQ(u.days[1].key, d0 + 1);
    CHECK_EQ(u.n_months, 2);
    CHECK_EQ(u.months[1].secs[0], 660);
    CHECK(fabsf(u.months[1].litres[0] - 130) < 0.01f);
    CHECK(u.dirty);
    for (int i = 0; i < 40; i++) irr_usage_add(&u, d0 + 3 + i, 1, 60, 1, true);
    CHECK_EQ(u.n_days, IRR_USAGE_DAYS);
    CHECK_EQ(u.days[0].key, d0 + 42);
    cJSON *j = irr_usage_to_json(&u);
    static irr_usage_t v;
    irr_usage_from_json(j, &v);
    cJSON_Delete(j);
    CHECK_EQ(v.n_days, u.n_days);
    CHECK_EQ(v.n_months, u.n_months);
    CHECK_EQ(v.months[v.n_months - 1].secs[0], 660);
    CHECK(fabsf(v.months[v.n_months - 1].other_l - 3) < 0.01f);
    CHECK(!v.dirty);
}

static void test_backup(void)
{
    irr_config_t c, d;
    setup_cfg(&c);
    snprintf(c.zones[1].name, sizeof(c.zones[1].name), "Roses");
    irr_location_t loc = { .lat = 32.9, .lon = 13.2, .name = "Tripoli", .weather_enabled = true, .tz_auto = true };
    irr_backup_meta_t m = { .product = "evapo", .model = "IRR-4", .fw = "0.1.0", .name = "Villa", .reason = "file" };
    cJSON *b = irr_backup_build(&c, &loc, 15, &m);
    CHECK(strcmp(cJSON_GetObjectItem(b, "format")->valuestring, IRR_BACKUP_FORMAT) == 0);
    CHECK(cJSON_GetObjectItem(b, "req") == NULL);
    char *txt = cJSON_PrintUnformatted(b);
    CHECK(strstr(txt, "pass") == NULL);                 /* no secrets */
    cJSON *p = cJSON_Parse(txt);
    cJSON_free(txt);

    /* round trip into a different config */
    irr_config_defaults(&d, 4);
    irr_backup_extra_t x = { 0 };
    CHECK(irr_backup_parse(p, "evapo", &d, &x) == NULL);
    CHECK(strcmp(d.zones[1].name, "Roses") == 0);
    CHECK_EQ(d.n_programs, c.n_programs);
    CHECK(x.has_location && x.location.lat > 32.8 && strcmp(x.location.name, "Tripoli") == 0);
    CHECK(x.has_manual && x.manual_default_min == 15);
    CHECK(irr_config_validate(&d, 4) == NULL);

    /* wrong product, newer schema, missing data */
    CHECK(irr_backup_parse(p, "lg-ac", &d, &x) != NULL);
    cJSON_ReplaceItemInObject(p, "schema", cJSON_CreateNumber(IRR_BACKUP_SCHEMA + 1));
    CHECK(irr_backup_parse(p, "evapo", &d, &x) != NULL);
    cJSON_ReplaceItemInObject(p, "schema", cJSON_CreateNumber(IRR_BACKUP_SCHEMA));
    cJSON_DeleteItemFromObject(p, "data");
    CHECK(irr_backup_parse(p, "evapo", &d, &x) != NULL);
    cJSON_ReplaceItemInObject(p, "format", cJSON_CreateString("other"));
    CHECK(irr_backup_parse(p, "evapo", &d, &x) != NULL);
    cJSON_Delete(p);

    /* 8-zone backup onto a 4-output unit fails validation */
    irr_config_defaults(&c, 8);
    cJSON *b8 = irr_backup_build(&c, NULL, 10, &m);
    irr_config_defaults(&d, 4);
    CHECK(irr_backup_parse(b8, "evapo", &d, NULL) == NULL);
    CHECK(irr_config_validate(&d, 4) != NULL);
    cJSON_Delete(b8);

    /* bare config from older firmware is still accepted */
    cJSON *bare = cJSON_GetObjectItem(cJSON_GetObjectItem(b, "data"), "config");
    irr_config_defaults(&d, 4);
    CHECK(irr_backup_parse(bare, "evapo", &d, &x) == NULL);
    CHECK(!x.has_location);
    CHECK(strcmp(d.zones[1].name, "Roses") == 0);
    cJSON_Delete(b);
}

static void test_soil(void)
{
    irr_config_t c;
    setup_cfg(&c);
    c.zones[0].max_cycle_s = c.zones[1].max_cycle_s = 0;
    irr_probe_cfg_t *pc = &c.probes[0];
    CHECK_EQ(pc->dry_mv, 2600);
    CHECK_EQ(pc->wet_mv, 1100);
    CHECK(fabsf(irr_probe_pct(pc, 1850) - 50) < 0.01f);
    CHECK(irr_probe_pct(pc, 2900) == 0);
    CHECK(irr_probe_pct(pc, 900) == 100);
    pc->zones = 1u << 0;                        /* zone 1 */
    CHECK(irr_config_validate(&c, 4) == NULL);

    reset_io();
    irr_engine_t e;
    irr_engine_init(&e, &c, &HOOKS);
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_NONE);   /* no reading yet */

    /* wet: zone 1 left out, zone 2 runs; deficit reset to 0 */
    e.deficit[0] = 20;
    irr_soil_update(&e, 0, 1100, 100);
    CHECK_EQ(e.probes[0].status, IRR_PROBE_OK);
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_WET);
    CHECK_EQ(irr_soil_zone_level(&e, 2), IRR_MOIST_NONE);
    CHECK(e.deficit[0] == 0);
    uint8_t lv[IRR_MAX_ZONES];
    irr_soil_levels(&e, lv);
    irr_slot_t s[IRR_MAX_SLOTS];
    uint16_t f;
    uint8_t wet;
    uint16_t n = irr_plan_program_soil(&c, &c.programs[0], NULL, e.deficit, lv, 6, true, s, IRR_MAX_SLOTS, &f, &wet);
    CHECK_EQ(n, 1);
    CHECK_EQ(s[0].zone, 2);
    CHECK_EQ(wet, 1);
    /* manual "run as programmed" ignores the probe */
    n = irr_plan_program_soil(&c, &c.programs[0], NULL, e.deficit, lv, 6, false, s, IRR_MAX_SLOTS, &f, &wet);
    CHECK_EQ(n, 2);

    /* every zone wet: the scheduled run is skipped as soil_wet */
    pc->zones = (1u << 0) | (1u << 1);
    irr_soil_update(&e, 0, 1100, 100);
    irr_now_t now = at(20000, 6, 0, 0, 100);
    n_events = 0;
    CHECK_EQ(irr_engine_run_program(&e, 1, IRR_SRC_SCHEDULE, true, &now), 1);
    CHECK_EQ(count_events(IRR_EV_SKIP), 1);
    CHECK_EQ(events[0].skip, IRR_SKIP_SOIL_WET);
    CHECK(strcmp(irr_skip_name(IRR_SKIP_SOIL_WET), "soil_wet") == 0);

    /* dry, water balance: the reading moves the deficit past the watering threshold */
    c.programs[0].adjust = IRR_ADJUST_WATER_BALANCE;
    irr_soil_update(&e, 0, 2600, 200);          /* 0 % */
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_DRY);
    CHECK(fabsf(e.deficit[0] - 70.0f / 35.0f * 12.5f) < 0.01f || e.deficit[0] == c.zones[0].taw);
    irr_soil_levels(&e, lv);
    n = irr_plan_program_soil(&c, &c.programs[0], NULL, e.deficit, lv, 6, true, s, IRR_MAX_SLOTS, &f, &wet);
    CHECK_EQ(n, 2);
    /* without correction a dry probe still forces at least the refill from the threshold */
    pc->correct = false;
    e.deficit[0] = e.deficit[1] = 0;
    n = irr_plan_program_soil(&c, &c.programs[0], NULL, e.deficit, lv, 6, true, s, IRR_MAX_SLOTS, &f, &wet);
    CHECK_EQ(n, 2);
    CHECK_EQ(s[0].seconds, irr_bucket_runtime(&c.zones[0], c.zones[0].taw * c.zones[0].mad, 1200));
    /* in between: the water balance decides (deficit 0 -> no water) */
    irr_soil_update(&e, 0, 1850, 300);          /* 50 % */
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_OK);
    irr_soil_levels(&e, lv);
    n = irr_plan_program_soil(&c, &c.programs[0], NULL, e.deficit, lv, 6, true, s, IRR_MAX_SLOTS, &f, &wet);
    CHECK_EQ(n, 0);
    CHECK_EQ(wet, 0);
    pc->correct = true;
    irr_soil_update(&e, 0, 1850, 300);          /* 50 % = (70-50)/35 * 12.5 mm */
    CHECK(fabsf(e.deficit[0] - 20.0f / 35.0f * 12.5f) < 0.01f);

    /* faults and stale readings fall back to the model */
    e.deficit[0] = 7;
    irr_soil_update(&e, 0, 20, 400);            /* cut wire / no supply */
    CHECK_EQ(e.probes[0].status, IRR_PROBE_LOW);
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_NONE);
    CHECK(e.deficit[0] == 7);
    irr_soil_update(&e, 0, 3290, 400);          /* pulled up to 3.3 V */
    CHECK_EQ(e.probes[0].status, IRR_PROBE_HIGH);
    irr_soil_update(&e, 0, 1850, 400);
    irr_soil_tick(&e, 400 + IRR_PROBE_STALE_S);
    CHECK_EQ(e.probes[0].status, IRR_PROBE_OK);
    irr_soil_tick(&e, 401 + IRR_PROBE_STALE_S);
    CHECK_EQ(e.probes[0].status, IRR_PROBE_STALE);
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_NONE);
    irr_soil_update(&e, 0, IRR_PROBE_NONE, 500);
    CHECK_EQ(e.probes[0].status, IRR_PROBE_OFF);

    /* second probe for zone 2 only; first assigned probe wins for zone 1 */
    c.probes[1].zones = (1u << 1);
    irr_soil_update(&e, 0, 1100, 600);
    irr_soil_update(&e, 1, 2600, 600);
    CHECK_EQ(irr_soil_zone_level(&e, 1), IRR_MOIST_WET);
    CHECK_EQ(irr_soil_zone_level(&e, 2), IRR_MOIST_WET);  /* probe 0 still lists zone 2 and wins */
    pc->zones = 1u << 0;
    CHECK_EQ(irr_soil_zone_level(&e, 2), IRR_MOIST_DRY);

    /* JSON round trip and state */
    pc->zones = (1u << 0) | (1u << 2);
    pc->dry_mv = 2450;
    cJSON *j = irr_json_config(&c);
    irr_config_t d;
    setup_cfg(&d);
    CHECK(irr_json_parse_config(j, &d) == NULL);
    CHECK_EQ(d.probes[0].zones, 5);
    CHECK_EQ(d.probes[0].dry_mv, 2450);
    CHECK_EQ(d.probes[1].zones, 2);
    cJSON_Delete(j);
    cJSON *st = cJSON_CreateObject();
    irr_json_soil_state(st, &e);
    cJSON *p0 = cJSON_GetArrayItem(cJSON_GetObjectItem(st, "probes"), 0);
    CHECK(strcmp(cJSON_GetObjectItem(p0, "status")->valuestring, "ok") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(p0, "level")->valuestring, "wet") == 0);
    cJSON_Delete(st);

    /* validation */
    pc->dry_pct = 80;
    CHECK(irr_config_validate(&c, 4) != NULL);
    pc->dry_pct = 35;
    pc->wet_mv = 2500;
    CHECK(irr_config_validate(&c, 4) != NULL);
    pc->wet_mv = 2900;                          /* probe that rises when wet is fine */
    CHECK(irr_config_validate(&c, 4) == NULL);
}

int main(void)
{
    test_calendar();
    test_days();
    test_cycle_soak();
    test_adjust();
    test_skip_rules();
    test_engine_schedule();
    test_engine_skip_and_manual();
    test_water_balance_rollover();
    test_json();
    test_validate();
    test_dormancy();
    test_api();
    test_output_hook();
    test_profile();
    test_budget();
    test_flow();
    test_forecast();
    test_usage();
    test_backup();
    test_soil();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
