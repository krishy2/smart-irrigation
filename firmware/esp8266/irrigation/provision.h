#pragma once
#include "../common/tasmota_settings.h"

/* Apply build-time config (local_config.h) or the Tasmota import on the first boot. */
void provision_first_boot(const tasmota_import_t *tas);
