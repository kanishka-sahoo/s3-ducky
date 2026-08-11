#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t mode_manager_init(void);
bool mode_manager_upload_mode(void);
esp_err_t mode_manager_set_upload_mode(bool enabled);

#ifdef __cplusplus
}
#endif
