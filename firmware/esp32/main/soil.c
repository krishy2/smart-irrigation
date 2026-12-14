/*
 * Capacitive soil moisture probes on ADC1 inputs selected in the web UI.
 *
 * Probe: the common 3-wire capacitive boards ("Capacitive Soil Moisture Sensor v1.2 / v2.0",
 * TLC555 version) or any probe with a 0..3.3 V analogue output that falls (or rises) with
 * moisture. Wiring and protection: docs/SOIL_PROBE.md.
 *
 * - Inputs offered: CONFIG_IRR_SOIL_GPIOS (per board). Only ADC1 pins: ADC2 does not work
 *   while Wi-Fi is on. A pin also used for the DS18B20 or the flow meter is refused.
 * - Probe supply: CONFIG_IRR_SOIL_PWR_GPIO switches it on for each reading (cost-down board).
 *   -1 = probe supply always on (ZoneFlow: the shared 5 V sensor rail also feeds the flow meter).
 * - Every 10 min: supply on, wait 500 ms, 32 samples per probe with eFuse calibration
 *   (curve fitting), drop the 8 lowest and 8 highest, average, supply off.
 *   The reading goes to the engine (irr_soil_update), which gates zones and corrects the
 *   water balance; out-of-range or stale readings fall back to the weather model.
 *
 * STATUS: not run on hardware.
 */
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define SOIL_PERIOD_MS  (10 * 60 * 1000)
#define SOIL_SETTLE_MS  500
#define SOIL_SAMPLES    32
#define SOIL_TRIM       8

static const char *TAG = "soil";

#define MAX_SOIL_PINS 8
static int s_pins[MAX_SOIL_PINS];
static int s_npins = -1;

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static SemaphoreHandle_t s_mx;          /* one reading at a time (task or HTTP) */
static TaskHandle_t s_task;
static int s_want[IRR_MAX_PROBES];

static bool adc1_channel(int pin, adc_channel_t *ch)
{
    adc_unit_t unit;
    return adc_oneshot_io_to_channel(pin, &unit, ch) == ESP_OK && unit == ADC_UNIT_1;
}

static void parse_pins(void)
{
    if (s_npins >= 0) return;
    s_npins = 0;
    char buf[sizeof(CONFIG_IRR_SOIL_GPIOS) + 1];
    strcpy(buf, CONFIG_IRR_SOIL_GPIOS);
    for (char *tok = strtok(buf, ", "); tok && s_npins < MAX_SOIL_PINS; tok = strtok(NULL, ", ")) {
        int p = atoi(tok);
        adc_channel_t ch;
        if (adc1_channel(p, &ch) && p != CONFIG_IRR_SOIL_PWR_GPIO) s_pins[s_npins++] = p;
        else ESP_LOGW(TAG, "GPIO%d is not an ADC1 input, not offered", p);
    }
}

bool board_soil_pin_ok(int pin)
{
    parse_pins();
    for (int i = 0; i < s_npins; i++) if (s_pins[i] == pin) return true;
    return false;
}

cJSON *board_soil_json(void)
{
    parse_pins();
    cJSON *j = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(j, "pins");
    for (int i = 0; i < s_npins; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "gpio", s_pins[i]);
        cJSON_AddItemToArray(a, x);
    }
    cJSON_AddNumberToObject(j, "probes", IRR_MAX_PROBES);
    cJSON_AddBoolToObject(j, "switched", CONFIG_IRR_SOIL_PWR_GPIO >= 0);
    return j;
}

static bool pin_usable(int pin)
{
    return board_soil_pin_ok(pin) && pin != g_set.temp_pin && pin != g_set.flow_pin;
}

static void power(bool on)
{
#if CONFIG_IRR_SOIL_PWR_GPIO >= 0
    gpio_set_level(CONFIG_IRR_SOIL_PWR_GPIO, on ? 1 : 0);
#else
    (void)on;
#endif
}

static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static int read_mv(int pin)
{
    adc_channel_t ch;
    if (!adc1_channel(pin, &ch)) return -1;
    adc_oneshot_chan_cfg_t cc = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_oneshot_config_channel(s_adc, ch, &cc) != ESP_OK) return -1;
    int v[SOIL_SAMPLES];
    for (int i = 0; i < SOIL_SAMPLES; i++) {
        int raw = 0, mv = 0;
        if (adc_oneshot_read(s_adc, ch, &raw) != ESP_OK) return -1;
        if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) v[i] = mv;
        else v[i] = raw * 3100 / 4095;      /* no eFuse data: rough */
        vTaskDelay(1);
    }
    qsort(v, SOIL_SAMPLES, sizeof(int), cmp_int);
    int sum = 0;
    for (int i = SOIL_TRIM; i < SOIL_SAMPLES - SOIL_TRIM; i++) sum += v[i];
    return sum / (SOIL_SAMPLES - 2 * SOIL_TRIM);
}

/* Read every configured probe. mv[i] = -1 where none. Returns false when nothing is configured. */
bool soil_read_now(int32_t mv[IRR_MAX_PROBES])
{
    int pins[IRR_MAX_PROBES];
    bool any = false;
    app_lock();
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        pins[i] = pin_usable(g_set.soil_pin[i]) ? g_set.soil_pin[i] : -1;
        any |= pins[i] >= 0;
    }
    app_unlock();
    for (int i = 0; i < IRR_MAX_PROBES; i++) mv[i] = IRR_PROBE_NONE;
    if (!any || !s_adc) return false;

    xSemaphoreTake(s_mx, portMAX_DELAY);
    power(true);
    vTaskDelay(pdMS_TO_TICKS(SOIL_SETTLE_MS));
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        if (pins[i] >= 0) {
            int v = read_mv(pins[i]);
            mv[i] = v < 0 ? 0 : v;          /* ADC error reads as "no signal" (fault) */
        }
    }
    power(false);
    xSemaphoreGive(s_mx);

    app_lock();
    irr_now_t now;
    app_now(&now);
    for (int i = 0; i < IRR_MAX_PROBES; i++) {
        if (pins[i] >= 0) irr_soil_update(&g_engine, (uint8_t)i, mv[i], now.mono_s);
    }
    app_unlock();
    app_notify();
    return true;
}

static void soil_task(void *arg)
{
    (void)arg;
    for (;;) {
        bool changed = false;
        app_lock();
        irr_now_t now;
        app_now(&now);
        for (int i = 0; i < IRR_MAX_PROBES; i++) {
            int p = pin_usable(g_set.soil_pin[i]) ? g_set.soil_pin[i] : -1;
            if (p != s_want[i]) {
                s_want[i] = p;
                changed = true;
                if (p < 0) irr_soil_update(&g_engine, (uint8_t)i, IRR_PROBE_NONE, now.mono_s);
                else ESP_LOGI(TAG, "probe %d on GPIO%d", i + 1, p);
            }
        }
        app_unlock();
        if (changed) app_notify();
        int32_t mv[IRR_MAX_PROBES];
        soil_read_now(mv);
        /* wake early when settings change (soil_settings_changed) */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SOIL_PERIOD_MS));
    }
}

void soil_settings_changed(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void soil_start(void)
{
    parse_pins();
    if (s_npins == 0) return;
#if CONFIG_IRR_SOIL_PWR_GPIO >= 0
    gpio_config_t pc = { .pin_bit_mask = 1ULL << CONFIG_IRR_SOIL_PWR_GPIO, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&pc);
    power(false);
#endif
    adc_oneshot_unit_init_cfg_t uc = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&uc, &s_adc) != ESP_OK) {
        ESP_LOGE(TAG, "ADC1 init failed");
        s_adc = NULL;
        return;
    }
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cc = { .unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_cali_create_scheme_curve_fitting(&cc, &s_cali) != ESP_OK) s_cali = NULL;
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t lc = { .unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_cali_create_scheme_line_fitting(&lc, &s_cali) != ESP_OK) s_cali = NULL;
#endif
    if (!s_cali) ESP_LOGW(TAG, "no ADC calibration data, readings are approximate");
    s_mx = xSemaphoreCreateMutex();
    for (int i = 0; i < IRR_MAX_PROBES; i++) s_want[i] = -2;
    xTaskCreate(soil_task, "soil", 3072, NULL, 3, &s_task);
}
