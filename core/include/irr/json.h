/*
 * JSON (de)serialisation of the configuration, using cJSON.
 * Field names match docs/HTTP_API.md and the web UI.
 */
#pragma once

#include "cJSON.h"
#include "irr/engine.h"
#include "irr/model.h"

#ifdef __cplusplus
extern "C" {
#endif

cJSON *irr_json_zone(const irr_zone_t *z);
cJSON *irr_json_program(const irr_program_t *p);
cJSON *irr_json_config(const irr_config_t *cfg);

/* Parsers update `out` in place (missing fields keep their value).
 * Return NULL on success or a static error message. */
const char *irr_json_parse_zone(const cJSON *j, irr_zone_t *out);
const char *irr_json_parse_program(const cJSON *j, irr_program_t *out);
const char *irr_json_parse_config(const cJSON *j, irr_config_t *out);

const char *irr_zone_type_name(irr_zone_type_t t);
const char *irr_adjust_name(irr_adjust_mode_t a);
const char *irr_event_name(irr_event_type_t t);
const char *irr_source_name(irr_source_t s);

#ifdef __cplusplus
}
#endif
