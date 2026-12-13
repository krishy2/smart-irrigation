/*
 * Flow meter on a pulse / contact input (ZoneFlow: FLOW terminal; or a free GPIO from the
 * DS18B20 list). Hall-effect sensors and reed-contact water meters both pull the input low;
 * the internal pull-up is enabled. Edges closer than 1.5 ms are ignored (contact bounce).
 */
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "flow";

#define MAX_PINS 10
static int s_pins[MAX_PINS];
static int s_npins = -1;
static int s_pin = -1;
static int s_want = -2;
static volatile uint32_t s_count;
static volatile int64_t s_last_us;
static uint32_t s_taken;
static bool s_isr_service;

static void add_list(const char *list)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", list);
    for (char *tok = strtok(buf, ", "); tok && s_npins < MAX_PINS; tok = strtok(NULL, ", ")) {
        int p = atoi(tok);
        bool dup = false;
        for (int i = 0; i < s_npins; i++) dup |= s_pins[i] == p;
        if (!dup && GPIO_IS_VALID_GPIO(p)) s_pins[s_npins++] = p;
    }
}

static void parse_pins(void)
{
    if (s_npins >= 0) return;
    s_npins = 0;
    add_list(CONFIG_IRR_FLOW_GPIOS);
    add_list(CONFIG_IRR_TEMP_GPIOS);
}

bool board_flow_pin_ok(int pin)
{
    parse_pins();
    for (int i = 0; i < s_npins; i++) if (s_pins[i] == pin) return true;
    return false;
}

cJSON *board_flow_pins_json(void)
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

static void IRAM_ATTR isr(void *arg)
{
    (void)arg;
    int64_t now = esp_timer_get_time();
    if (now - s_last_us < 1500) return;
    s_last_us = now;
    s_count++;
}

static void apply(int pin)
{
    if (s_pin >= 0) {
        gpio_isr_handler_remove(s_pin);
        gpio_set_intr_type(s_pin, GPIO_INTR_DISABLE);
    }
    s_pin = board_flow_pin_ok(pin) && pin != g_set.temp_pin ? pin : -1;
    if (s_pin < 0) return;
    if (!s_isr_service) {
        esp_err_t err = gpio_install_isr_service(0);
        s_isr_service = err == ESP_OK || err == ESP_ERR_INVALID_STATE;
    }
    gpio_config_t c = {
        .pin_bit_mask = 1ULL << s_pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    gpio_config(&c);
    s_taken = s_count;
    if (gpio_isr_handler_add(s_pin, isr, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "GPIO%d interrupt failed", s_pin);
        s_pin = -1;
        return;
    }
    ESP_LOGI(TAG, "flow meter on GPIO%d", s_pin);
}

uint32_t flow_take(void)
{
    if (g_set.flow_pin != s_want) {
        s_want = g_set.flow_pin;
        apply(s_want);
    }
    uint32_t c = s_count;
    uint32_t n = c - s_taken;
    s_taken = c;
    return s_pin >= 0 ? n : 0;
}
