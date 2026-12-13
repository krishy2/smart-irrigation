/*
 * DS18B20 garden temperature on a GPIO selected in the web UI (1-Wire, bit-banged, one sensor).
 * Same behaviour and JSON as the Sonoff firmware (firmware/esp8266/irrigation/temp.cpp).
 *
 * The GPIOs offered are CONFIG_IRR_TEMP_GPIOS (per board, menuconfig): only pins that are free
 * on that board. Wiring: DQ with a 4.7 kΩ pull-up to 3.3 V.
 */
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TEMP_PERIOD_MS 15000
#define TEMP_CONV_MS   800

static const char *TAG = "temp";
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_pin = -1;
static uint8_t s_fails;
static bool s_valid;
static float s_c;
static const char *s_err;

/* ------------------------------------------------------------ pin list */

#define MAX_TEMP_PINS 8
static int s_pins[MAX_TEMP_PINS];
static int s_npins = -1;

static void parse_pins(void)
{
    if (s_npins >= 0) return;
    s_npins = 0;
    char buf[sizeof(CONFIG_IRR_TEMP_GPIOS) + 1];
    strcpy(buf, CONFIG_IRR_TEMP_GPIOS);
    for (char *tok = strtok(buf, ", "); tok && s_npins < MAX_TEMP_PINS; tok = strtok(NULL, ", ")) {
        int p = atoi(tok);
        if (GPIO_IS_VALID_OUTPUT_GPIO(p)) s_pins[s_npins++] = p;
    }
}

bool board_temp_pin_ok(int pin)
{
    parse_pins();
    for (int i = 0; i < s_npins; i++) if (s_pins[i] == pin) return true;
    return false;
}

cJSON *board_temp_pins_json(void)
{
    parse_pins();
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < s_npins; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "gpio", s_pins[i]);
        cJSON_AddItemToArray(a, x);
    }
    return a;
}

/* ------------------------------------------------------------ 1-Wire */

static inline void bus_low(void) { gpio_set_level(s_pin, 0); }
static inline void bus_release(void) { gpio_set_level(s_pin, 1); }   /* open drain */
static inline bool bus_read(void) { return gpio_get_level(s_pin); }

static bool ow_reset(void)
{
    bus_release();
    for (int i = 0; i < 125 && !bus_read(); i++) esp_rom_delay_us(2);
    if (!bus_read()) return false;
    bus_low();
    esp_rom_delay_us(480);
    taskENTER_CRITICAL(&s_mux);
    bus_release();
    esp_rom_delay_us(70);
    bool present = !bus_read();
    taskEXIT_CRITICAL(&s_mux);
    esp_rom_delay_us(410);
    return present;
}

static void ow_write_bit(bool b)
{
    taskENTER_CRITICAL(&s_mux);
    bus_low();
    esp_rom_delay_us(b ? 6 : 60);
    bus_release();
    taskEXIT_CRITICAL(&s_mux);
    esp_rom_delay_us(b ? 64 : 10);
}

static bool ow_read_bit(void)
{
    taskENTER_CRITICAL(&s_mux);
    bus_low();
    esp_rom_delay_us(3);
    bus_release();
    esp_rom_delay_us(10);
    bool b = bus_read();
    taskEXIT_CRITICAL(&s_mux);
    esp_rom_delay_us(53);
    return b;
}

static void ow_write(uint8_t v)
{
    for (int i = 0; i < 8; i++) ow_write_bit((v >> i) & 1);
}

static uint8_t ow_read(void)
{
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint8_t)ow_read_bit() << i;
    return v;
}

static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t crc = 0;
    while (n--) {
        uint8_t in = *p++;
        for (int i = 0; i < 8; i++) {
            uint8_t mix = (crc ^ in) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
            in >>= 1;
        }
    }
    return crc;
}

/* ------------------------------------------------------------ task */

static void set_engine(bool valid, float c)
{
    app_lock();
    irr_sensors_t s = g_engine.sensors;
    s.has_temp = valid;
    s.temp_c = c;
    irr_engine_set_sensors(&g_engine, &s);
    app_unlock();
}

static void fail(const char *err)
{
    s_err = err;
    if (++s_fails >= 3 && s_valid) {
        s_valid = false;
        set_engine(false, 0);
        app_notify();
    }
}

static void apply_pin(int pin)
{
    if (s_pin >= 0) gpio_reset_pin(s_pin);
    s_pin = board_temp_pin_ok(pin) ? pin : -1;
    s_fails = 0;
    s_valid = false;
    s_err = NULL;
    set_engine(false, 0);
    if (s_pin < 0) return;
    gpio_reset_pin(s_pin);
    gpio_set_level(s_pin, 1);
    gpio_set_direction(s_pin, GPIO_MODE_INPUT_OUTPUT_OD);
    ESP_LOGI(TAG, "DS18B20 on GPIO%d", s_pin);
}

static void read_once(void)
{
    if (!ow_reset()) return fail("not_found");
    ow_write(0xCC);                 /* SKIP ROM */
    ow_write(0x44);                 /* CONVERT T */
    gpio_set_direction(s_pin, GPIO_MODE_INPUT_OUTPUT);     /* strong pull-up (parasite power) */
    vTaskDelay(pdMS_TO_TICKS(TEMP_CONV_MS));
    gpio_set_direction(s_pin, GPIO_MODE_INPUT_OUTPUT_OD);
    if (!ow_reset()) return fail("not_found");
    ow_write(0xCC);
    ow_write(0xBE);                 /* READ SCRATCHPAD */
    uint8_t b[9];
    for (int i = 0; i < 9; i++) b[i] = ow_read();
    if (crc8(b, 8) != b[8] || (b[4] & 0x9F) != 0x1F) return fail("crc");
    int16_t raw = (int16_t)((b[1] << 8) | b[0]);
    if (raw == 0x0550 && !s_valid) return;      /* 85.0 °C power-on value */
    float c = raw / 16.0f + g_set.temp_offset;
    if (c < -55 || c > 125) return fail("crc");
    bool changed = !s_valid || (int)(c * 10) != (int)(s_c * 10);
    s_c = c;
    s_valid = true;
    s_fails = 0;
    s_err = NULL;
    set_engine(true, c);
    if (changed) app_notify();
}

static void temp_task(void *arg)
{
    (void)arg;
    int want = -2;
    TickType_t next = 0;
    for (;;) {
        if (g_set.temp_pin != want) {
            want = g_set.temp_pin;
            apply_pin(want);
            next = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
            app_notify();
        }
        if (s_pin >= 0 && (int32_t)(xTaskGetTickCount() - next) >= 0) {
            next = xTaskGetTickCount() + pdMS_TO_TICKS(TEMP_PERIOD_MS);
            read_once();
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void temp_start(void)
{
    parse_pins();
    if (s_npins > 0) xTaskCreate(temp_task, "temp", 3072, NULL, 3, NULL);
}

/* sensors.temp (°C, 1 decimal, null without a reading), sensors.temp_error when reads fail. */
void temp_json(cJSON *sens)
{
    if (s_pin < 0) return;
    if (s_valid) cJSON_AddNumberToObject(sens, "temp", (int)(s_c * 10 + (s_c < 0 ? -0.5f : 0.5f)) / 10.0);
    else cJSON_AddNullToObject(sens, "temp");
    if (s_err && s_fails) cJSON_AddStringToObject(sens, "temp_error", s_err);
}
