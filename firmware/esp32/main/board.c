#include "board.h"

#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "sdkconfig.h"

#ifndef CONFIG_IRR_BOARD_ZONEFLOW_A

static const char *TAG = "board";
static i2c_master_bus_handle_t s_bus;

/* ------------------------------------------------------------ GPIO relays */
#if defined(CONFIG_IRR_BOARD_GENERIC_GPIO) || defined(CONFIG_IRR_BOARD_WAVESHARE_RELAY_6CH) || \
    defined(CONFIG_IRR_BOARD_EVAPO_A)

#define MAX_GPIO_OUT 16
static int s_pins[MAX_GPIO_OUT];
static uint8_t s_n;
static bool s_active_high = true;

#ifdef CONFIG_IRR_BOARD_WAVESHARE_RELAY_6CH
/* Waveshare wiki: CH1..CH6 = GPIO1, 2, 41, 42, 45, 46. Verify on hardware. */
static board_info_t s_info = { "Waveshare ESP32-S3-Relay-6CH", 6, 4, 4 };
static void load_pins(void)
{
    static const int pins[] = { 1, 2, 41, 42, 45, 46 };
    s_n = 6;
    memcpy(s_pins, pins, sizeof(pins));
    s_active_high = true;
}
#elif defined(CONFIG_IRR_BOARD_EVAPO_A)
/* Evapo rev A (hardware/evapo-a): Z0103MN triacs driven straight from the GPIO through
 * 220R, positive gate current. Zones 1..8 = GPIO16, 17, 18, 19, 23, 25, 26, 27; master
 * valve (MV terminal) = GPIO4, always the last output. The 4-zone build fits zones 1..4. */
static board_info_t s_info = { "Evapo rev A", 0, 0, 0 };
static void load_pins(void)
{
    static const int zones[] = { 16, 17, 18, 19, 23, 25, 26, 27 };
    s_n = 0;
    for (int i = 0; i < CONFIG_IRR_EVAPO_ZONES; i++) {
        s_pins[s_n++] = zones[i];
    }
    s_pins[s_n++] = 4;
    s_active_high = true;
    s_info.n_outputs = s_n;
    s_info.n_zones = CONFIG_IRR_EVAPO_ZONES;
    s_info.master_output = s_n - 1;
}
#else
static board_info_t s_info = { "Generic GPIO", 0, 0, BOARD_NO_MASTER };
static void load_pins(void)
{
    char buf[sizeof(CONFIG_IRR_RELAY_GPIOS)];
    strcpy(buf, CONFIG_IRR_RELAY_GPIOS);
    for (char *tok = strtok(buf, ", "); tok && s_n < MAX_GPIO_OUT; tok = strtok(NULL, ", ")) {
        s_pins[s_n++] = atoi(tok);
    }
#ifdef CONFIG_IRR_RELAY_ACTIVE_HIGH
    s_active_high = true;
#else
    s_active_high = false;
#endif
    s_info.n_outputs = s_n;
    s_info.n_zones = s_n;
}
#endif

static esp_err_t outputs_init(void)
{
    load_pins();
    for (uint8_t i = 0; i < s_n; i++) {
        gpio_reset_pin(s_pins[i]);
        gpio_set_direction(s_pins[i], GPIO_MODE_OUTPUT);
        gpio_set_level(s_pins[i], s_active_high ? 0 : 1);
#ifdef CONFIG_IRR_BOARD_EVAPO_A
        /* ~8 mA of gate current: strongest drive so the pin stays near 3.3 V. */
        gpio_set_drive_capability(s_pins[i], GPIO_DRIVE_CAP_3);
#endif
    }
    return ESP_OK;
}

void board_set_output(uint8_t idx, bool on)
{
    if (idx < s_n) {
        gpio_set_level(s_pins[idx], on == s_active_high ? 1 : 0);
    }
}

#endif

/* ------------------------------------------------------- TCA9554 relays */
#ifdef CONFIG_IRR_BOARD_WAVESHARE_8DI_8RO

/* Waveshare wiki: relays on TCA9554 EXIO1..8, I2C SDA 42 / SCL 41 (shared with RTC).
 * Address assumed 0x20. Verify on hardware. */
static board_info_t s_info = { "Waveshare ESP32-S3-ETH-8DI-8RO", 8, 8, BOARD_NO_MASTER };
static i2c_master_dev_handle_t s_exp;
static uint8_t s_state;

static esp_err_t exp_write(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return i2c_master_transmit(s_exp, b, 2, 100);
}

static esp_err_t outputs_init(void)
{
    if (!s_bus) {
        return ESP_ERR_INVALID_STATE;
    }
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CONFIG_IRR_TCA9554_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_bus, &dc, &s_exp));
    s_state = 0;
    esp_err_t err = exp_write(0x01, 0x00);      /* outputs low */
    if (err == ESP_OK) {
        err = exp_write(0x03, 0x00);            /* all pins output */
    }
    return err;
}

void board_set_output(uint8_t idx, bool on)
{
    if (idx >= 8) {
        return;
    }
    uint8_t n = on ? (s_state | (1u << idx)) : (s_state & ~(1u << idx));
    if (exp_write(0x01, n) == ESP_OK) {
        s_state = n;
    } else {
        ESP_LOGE(TAG, "TCA9554 write failed");
    }
}
#endif

/* ------------------------------------------------------------ common */

const board_info_t *board_info(void)
{
    return &s_info;
}

void board_all_off(void)
{
    for (uint8_t i = 0; i < s_info.n_outputs; i++) {
        board_set_output(i, false);
    }
}

void board_heartbeat(void) {}
const char *board_fault(void) { return NULL; }
bool board_rtc_read(time_t *utc) { (void)utc; return false; }
void board_rtc_write(time_t utc) { (void)utc; }

i2c_master_bus_handle_t board_i2c(void)
{
    return s_bus;
}

bool board_has_rain_input(void)
{
    return CONFIG_IRR_RAIN_GPIO >= 0;
}

bool board_rain_wet(void)
{
#if CONFIG_IRR_RAIN_GPIO >= 0
    int lvl = gpio_get_level(CONFIG_IRR_RAIN_GPIO);
#ifdef CONFIG_IRR_RAIN_ACTIVE_LOW
    return lvl == 0;
#else
    return lvl == 1;
#endif
#else
    return false;
#endif
}

bool board_button_pressed(void)
{
#if CONFIG_IRR_BUTTON_GPIO >= 0
    return gpio_get_level(CONFIG_IRR_BUTTON_GPIO) == 0;
#else
    return false;
#endif
}

esp_err_t board_init(void)
{
#if CONFIG_IRR_I2C_SDA >= 0 && CONFIG_IRR_I2C_SCL >= 0
    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = CONFIG_IRR_I2C_SDA,
        .scl_io_num = CONFIG_IRR_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bc, &s_bus) != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed");
        s_bus = NULL;
    }
#endif
#if CONFIG_IRR_RAIN_GPIO >= 0
    gpio_config_t rc = {
        .pin_bit_mask = 1ULL << CONFIG_IRR_RAIN_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&rc);
#endif
#if CONFIG_IRR_BUTTON_GPIO >= 0
    gpio_config_t bt = {
        .pin_bit_mask = 1ULL << CONFIG_IRR_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&bt);
#endif
    esp_err_t err = outputs_init();
    ESP_LOGI(TAG, "%s: %u outputs (%s)", s_info.name, s_info.n_outputs, esp_err_to_name(err));
    return err;
}

#endif /* !CONFIG_IRR_BOARD_ZONEFLOW_A */
