/*
 * Sonoff 4CH R2 hardware: 4 relays, 4 buttons, blue LED.
 *
 *   Relay 1..4: GPIO12, GPIO5, GPIO4, GPIO15 (active high)
 *   Button 1..4: GPIO0, GPIO9, GPIO10, GPIO14 (active low)
 *   LED: GPIO13 (active low)
 *
 * Free GPIOs for a DS18B20 (Sonoff 4CH / 4CH Pro, ESP8285): GPIO2 (boot strap pin, the
 * sensor's pull-up keeps it high as required), GPIO3 (RX) and GPIO1 (TX) on the programming
 * header. Relay, button, LED and flash pins (6..11) are never offered.
 *
 * Safety:
 * - preinit() drives all relays low before anything else runs (valves off on boot).
 * - Every relay has a hardware runtime cap enforced here, independent of the engine.
 * - A hung loop() trips the ESP8266 hardware/software watchdog; the reset turns all relays off.
 */
#include "app.h"

static const uint8_t RELAY[N_OUTPUTS] = { 12, 5, 4, 15 };
static const uint8_t BUTTON[4] = { 0, 9, 10, 14 };
#define LED_PIN 13

/* DS18B20 candidates, in UI order. note: what using the pin costs. */
static const struct { uint8_t gpio; const char *note; } TEMP_PINS[] = {
    { 2, nullptr }, { 3, "rx" }, { 1, "tx" },
};

bool board_temp_pin_ok(int pin)
{
    for (const auto &p : TEMP_PINS) if (p.gpio == pin) return true;
    return false;
}

cJSON *board_temp_pins_json()
{
    cJSON *a = cJSON_CreateArray();
    for (const auto &p : TEMP_PINS) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "gpio", p.gpio);
        if (p.note) cJSON_AddStringToObject(x, "note", p.note);
        cJSON_AddItemToArray(a, x);
    }
    return a;
}

/* The serial pins double as sensor inputs: log off when GPIO1 (TX) is used, input off for GPIO3 (RX). */
void board_serial_apply()
{
    static int8_t mode = -1;    /* 0 = full, 1 = TX only, 2 = off */
    bool tx = g_set.temp_pin == 1 || g_set.flow_pin == 1;
    bool rx = g_set.temp_pin == 3 || g_set.flow_pin == 3;
    int8_t want = tx ? 2 : rx ? 1 : 0;
    if (want == mode) return;
    mode = want;
    Serial.end();
    if (want == 0) Serial.begin(115200);
    if (want == 1) Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
}

static bool s_on[N_OUTPUTS];
static uint32_t s_on_since[N_OUTPUTS];     /* millis() */

extern "C" void preinit(void)
{
    for (uint8_t p : RELAY) {
        pinMode(p, OUTPUT);
        digitalWrite(p, LOW);
    }
}

void board_set_output(uint8_t idx, bool on)
{
    if (idx >= N_OUTPUTS) return;
    if (on && !s_on[idx]) s_on_since[idx] = millis();
    s_on[idx] = on;
    digitalWrite(RELAY[idx], on ? HIGH : LOW);
}

void board_all_off()
{
    for (uint8_t i = 0; i < N_OUTPUTS; i++) board_set_output(i, false);
}

void board_init()
{
    board_all_off();
    for (uint8_t p : BUTTON) pinMode(p, INPUT_PULLUP);
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, HIGH);
}

/* ------------------------------------------------------------------ safety */

static void runtime_cap()
{
    uint32_t now = millis();
    for (uint8_t i = 0; i < N_OUTPUTS; i++) {
        if (!s_on[i]) continue;
        bool master = g_cfg.master.enabled && g_cfg.master.output == i;
        uint32_t cap = HW_MAX_RUN_S;
        if (!master && g_cfg.max_zone_runtime_s + HW_GRACE_S < cap) cap = g_cfg.max_zone_runtime_s + HW_GRACE_S;
        if (now - s_on_since[i] > cap * 1000UL) {
            uint32_t ran = (now - s_on_since[i]) / 1000;
            irr_now_t n;
            app_now(&n);
            irr_engine_stop_all(&g_engine, &n);
            board_all_off();
            irr_event_t ev = {};
            ev.type = IRR_EV_SAFETY_STOP;
            ev.zone = 0;
            for (uint8_t z = 0; z < g_cfg.n_zones; z++) {
                if (g_cfg.zones[z].output == i) ev.zone = g_cfg.zones[z].id;
            }
            ev.source = IRR_SRC_MANUAL;
            ev.seconds = ran;
            app_on_event(&ev);
            Serial.printf("SAFETY: output %u on for %lu s, all off\n", i + 1, (unsigned long)ran);
        }
    }
}

/* ----------------------------------------------------------------- buttons */

static uint32_t s_down_since[4];
static bool s_down[4];

static void button_short(uint8_t b)
{
    irr_now_t n;
    app_now(&n);
    for (uint8_t z = 0; z < g_cfg.n_zones; z++) {
        const irr_zone_t &zn = g_cfg.zones[z];
        if (zn.output != b) continue;
        irr_status_t st;
        irr_engine_status(&g_engine, &n, &st);
        if (st.zone == zn.id) irr_engine_stop_zone(&g_engine, zn.id, &n);
        else irr_engine_run_zone(&g_engine, zn.id, (uint32_t)g_set.manual_default_min * 60, IRR_SRC_MANUAL, &n);
        app_notify();
        return;
    }
}

static void buttons()
{
    uint32_t now = millis();
    for (uint8_t b = 0; b < 4; b++) {
        bool down = digitalRead(BUTTON[b]) == LOW;
        if (down && !s_down[b]) {
            s_down[b] = true;
            s_down_since[b] = now;
        } else if (!down && s_down[b]) {
            s_down[b] = false;
            uint32_t held = now - s_down_since[b];
            if (held < 50) continue;                    /* bounce */
            if (b == 0 && held >= 30000) app_factory_reset();
            else if (b == 0 && held >= 10000) net_force_ap();
            else if (held < 2000) button_short(b);
        }
    }
}

/* --------------------------------------------------------------------- LED */

static void led()
{
    /* AP: fast blink. No Wi-Fi: slow blink. MQTT enabled but down: short flash every 2 s. Else on. */
    uint32_t t = millis();
    bool on;
    if (g_net.ap_active) on = (t / 150) & 1;
    else if (!g_net.sta_connected) on = (t / 1000) & 1;
    else if (g_set.mqtt_enabled && !mqtt_connected()) on = (t % 2000) < 200;
    else on = true;
    digitalWrite(LED_PIN, on ? LOW : HIGH);
}

void board_loop()
{
    runtime_cap();
    buttons();
    led();
}
