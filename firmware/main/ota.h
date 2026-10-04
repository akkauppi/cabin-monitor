#pragma once
#include "config.h"
#include "cJSON.h"
#include <stdbool.h>
void cabin_ota_init(void);
void cabin_ota_report(cJSON *report);
/* Only the upload task downloads. TLS, signed image, SHA256, board, project,
 * version and ELF identity must all match before changing the boot slot. */
bool cabin_ota_install(const cabin_config_t *config, const cJSON *manifest);
void cabin_ota_validate(bool healthy, bool cloud_acknowledged);
