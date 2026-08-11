#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCRIPT_STORAGE_BASE_PATH "/scripts"
#define SCRIPT_STORAGE_PAYLOAD_PATH SCRIPT_STORAGE_BASE_PATH "/payload.txt"
#define SCRIPT_STORAGE_MAX_SCRIPT_SIZE (256U * 1024U)

esp_err_t script_storage_mount_app(void);
esp_err_t script_storage_prepare_usb(void);
esp_err_t script_storage_ensure_defaults(void);
esp_err_t script_storage_read_payload(char **script, size_t *length);
void script_storage_free_payload(char *script);

#ifdef __cplusplus
}
#endif
