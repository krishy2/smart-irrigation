/*
 * DS18B20 garden temperature on a selectable GPIO (1-Wire, bit-banged, one sensor on the bus).
 *
 * Wiring: DQ to the selected GPIO with a 4.7 kΩ pull-up to 3.3 V, VDD to 3.3 V (parasite power
 * also works: the pin drives the bus high during the conversion).
 *
 * Every TEMP_PERIOD_MS: reset, SKIP ROM, CONVERT T; 800 ms later: reset, SKIP ROM, READ
 * SCRATCHPAD, CRC check. The reading feeds the engine's freeze rule (irr_sensors_t.temp_c).
 * Three failed reads in a row clear the value.
 */
#include "app.h"

#define TEMP_PERIOD_MS 15000
#define TEMP_CONV_MS   800

static int8_t s_pin = -1;
static uint32_t s_conv_at;          /* millis() when CONVERT T was sent, 0 = idle */
static uint32_t s_next = 0;
static uint8_t s_fails;
static bool s_valid;
static float s_c;
static const char *s_err;

/* ------------------------------------------------------------ 1-Wire bits */

static inline void bus_low() { GPOC = 1u << s_pin; GPES = 1u << s_pin; }
static inline void bus_release() { GPEC = 1u << s_pin; }
static inline bool bus_read() { return GPIP(s_pin); }

static bool ow_reset()
{
    noInterrupts();
    bus_release();
    interrupts();
    for (int i = 0; i < 125 && !bus_read(); i++) delayMicroseconds(2);   /* bus must idle high */
    if (!bus_read()) return false;
    noInterrupts();
    bus_low();
    interrupts();
    delayMicroseconds(480);
    noInterrupts();
    bus_release();
    delayMicroseconds(70);
    bool present = !bus_read();
    interrupts();
    delayMicroseconds(410);
    return present;
}

static void ow_write_bit(bool b)
{
    noInterrupts();
    bus_low();
    delayMicroseconds(b ? 6 : 60);
    bus_release();
    interrupts();
    delayMicroseconds(b ? 64 : 10);
}

static bool ow_read_bit()
{
    noInterrupts();
    bus_low();
    delayMicroseconds(3);
    bus_release();
    delayMicroseconds(10);
    bool b = bus_read();
    interrupts();
    delayMicroseconds(53);
    return b;
}

static void ow_write(uint8_t v)
{
    for (uint8_t i = 0; i < 8; i++) ow_write_bit((v >> i) & 1);
}

static uint8_t ow_read()
{
    uint8_t v = 0;
    for (uint8_t i = 0; i < 8; i++) v |= (uint8_t)ow_read_bit() << i;
    return v;
}

static uint8_t crc8(const uint8_t *p, uint8_t n)
{
    uint8_t crc = 0;
    while (n--) {
        uint8_t in = *p++;
        for (uint8_t i = 0; i < 8; i++) {
            uint8_t mix = (crc ^ in) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
            in >>= 1;
        }
    }
    return crc;
}

/* ------------------------------------------------------------------ public */

/* (Re)configure from g_set.temp_pin. GPIO1/3 are the serial pins: the log is turned off on GPIO1
 * (TX), serial input on GPIO3 (RX). */
void temp_start()
{
    if (s_pin == 1 || s_pin == 3) {
        Serial.end();
        Serial.begin(115200);
    }
    s_pin = board_temp_pin_ok(g_set.temp_pin) ? g_set.temp_pin : -1;
    s_conv_at = 0;
    s_next = millis() + 1000;
    s_fails = 0;
    s_valid = false;
    s_err = nullptr;
    if (s_pin == 1) Serial.end();
    if (s_pin == 3) {
        Serial.end();
        Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
    }
    if (s_pin >= 0) {
        pinMode(s_pin, INPUT);      /* selects the GPIO function; the external pull-up holds the bus */
        GPOC = 1u << s_pin;
    }
    irr_sensors_t s = g_engine.sensors;
    s.has_temp = false;
    irr_engine_set_sensors(&g_engine, &s);
}

static void fail(const char *err)
{
    s_err = err;
    if (++s_fails >= 3 && s_valid) {
        s_valid = false;
        irr_sensors_t s = g_engine.sensors;
        s.has_temp = false;
        irr_engine_set_sensors(&g_engine, &s);
        app_notify();
    }
}

void temp_loop()
{
    if (s_pin < 0) return;
    uint32_t now = millis();
    if (!s_conv_at) {
        if ((int32_t)(now - s_next) < 0) return;
        s_next = now + TEMP_PERIOD_MS;
        if (!ow_reset()) return fail("not_found");
        ow_write(0xCC);             /* SKIP ROM */
        ow_write(0x44);             /* CONVERT T */
        noInterrupts();
        GPOS = 1u << s_pin;         /* strong pull-up for parasite-powered sensors */
        GPES = 1u << s_pin;
        interrupts();
        s_conv_at = now | 1;
        return;
    }
    if (now - s_conv_at < TEMP_CONV_MS) return;
    s_conv_at = 0;
    bus_release();
    if (!ow_reset()) return fail("not_found");
    ow_write(0xCC);
    ow_write(0xBE);                 /* READ SCRATCHPAD */
    uint8_t b[9];
    for (uint8_t &x : b) x = ow_read();
    if (crc8(b, 8) != b[8] || (b[4] & 0x9F) != 0x1F) return fail("crc");   /* b[4]: config register */
    int16_t raw = (int16_t)((b[1] << 8) | b[0]);
    if (raw == 0x0550 && !s_valid) return;      /* 85.0 °C power-on value: no conversion yet */
    float c = raw / 16.0f + g_set.temp_offset;
    if (c < -55 || c > 125) return fail("crc");
    bool changed = !s_valid || (int)(c * 10) != (int)(s_c * 10);
    s_c = c;
    s_valid = true;
    s_fails = 0;
    s_err = nullptr;
    irr_sensors_t s = g_engine.sensors;
    s.has_temp = true;
    s.temp_c = c;
    irr_engine_set_sensors(&g_engine, &s);
    if (changed) app_notify();
}

/* sensors.temp (°C, 1 decimal, null without a reading), sensors.temp_error when the read fails. */
void temp_json(cJSON *sens)
{
    if (s_pin < 0) return;
    if (s_valid) cJSON_AddNumberToObject(sens, "temp", (int)(s_c * 10 + (s_c < 0 ? -0.5f : 0.5f)) / 10.0);
    else cJSON_AddNullToObject(sens, "temp");
    if (s_err && s_fails) cJSON_AddStringToObject(sens, "temp_error", s_err);
}
