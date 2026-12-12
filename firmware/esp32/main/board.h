/*
 * Hardware abstraction. One implementation per board, selected in menuconfig.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#include <time.h>

#define BOARD_NO_MASTER 0xFF

typedef struct {
    const char *name;
    uint8_t n_outputs;      /* outputs available for zones + master valve/pump */
    uint8_t n_zones;        /* default zone count (outputs 0..n_zones-1) */
    uint8_t master_output;  /* dedicated master/pump output, BOARD_NO_MASTER if none */
} board_info_t;

esp_err_t board_init(void);
const board_info_t *board_info(void);

/* Switch an output. Always safe to call; out-of-range indexes are ignored. */
void board_set_output(uint8_t idx, bool on);
void board_all_off(void);

/* Raw inputs */
bool board_rain_wet(void);          /* false when no rain sensor configured */
bool board_has_rain_input(void);
bool board_button_pressed(void);

/* Called by the control loop every second. Boards with a hardware watchdog on the
 * valve drive (ZoneFlow keep-alive) stop driving outputs when this stops. */
void board_heartbeat(void);

/* Last hardware fault, or NULL. */
const char *board_fault(void);

/* Battery-backed RTC, if fitted. Return false when not available/invalid. */
bool board_rtc_read(time_t *utc);
void board_rtc_write(time_t utc);

/* Shared I2C bus (OLED, expander, sensors). NULL when the board has none. */
i2c_master_bus_handle_t board_i2c(void);
