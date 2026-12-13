/*
 * Master / zone extender link (docs/LINK.md).
 *
 * One unit is the controller ("master"): it owns schedule, weather, UI and integrations.
 * Other units in "extender" role only switch their outputs on the master's command.
 * Transport: MQTT. The master runs a small built-in broker (link_broker.c) on LINK_PORT;
 * extenders connect to it as MQTT clients with the master's pairing code.
 *
 * Output numbering on the master: 0..15 = own board, 16*(slot+1) + channel = extender `slot`.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#define LINK_SLOTS 3
#define LINK_PORT 1884
#define LINK_STRIDE 16
#define LINK_FAILSAFE_S 10      /* extender: all off when no command for this long */
#define LINK_REFRESH_MS 2000    /* master: re-sends the output mask this often */

typedef enum { ROLE_CONTROLLER = 0, ROLE_EXTENDER = 1 } link_role_t;

typedef struct {
    char id[13];            /* MAC hex, "" = free slot */
    char name[32];
    uint8_t outputs;
} link_peer_t;

void link_start(void);

/* Master: output index helpers (all thread safe). */
bool link_output_valid(uint8_t output);
bool link_output_online(uint8_t output);
static inline bool link_is_remote(uint8_t output) { return output >= LINK_STRIDE && output != 0xFF; }

/* Master: engine output hook for remote outputs (call with app_lock held). */
void link_set_output(uint8_t output, bool on);
void link_all_off(void);

/* Admin actions (take app_lock themselves; do not hold it). */
const char *link_remove(int slot);
const char *link_rename(int slot, const char *name);
void link_new_code(void);
/* Extender: master address or pairing code changed. */
void link_reconfigure(void);

/* Extender: summary for the OLED. */
void link_ext_summary(bool *connected, bool *failsafe, uint16_t *mask);

/* Status for /api/link and the UI. */
cJSON *link_status_json(void);
/* Master: extender outputs for the zone editor: [{"output":16,"label":"Shed 1","online":true}] */
cJSON *link_outputs_json(void);
