#include "mode_manager.h"

#include <stdint.h>

#include "nvs.h"
#include "nvs_flash.h"

#define MODE_NAMESPACE "s3ducky"
#define MODE_KEY "upload"

static bool s_upload_mode;

esp_err_t mode_manager_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        return err;
    }

    nvs_handle_t nvs;
    err = nvs_open(MODE_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        /* New boards must expose the editable drive before they can send HID input. */
        s_upload_mode = true;
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    uint8_t value = 0;
    err = nvs_get_u8(nvs, MODE_KEY, &value);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        s_upload_mode = true;
        return ESP_OK;
    }
    if (err == ESP_OK) {
        s_upload_mode = value != 0;
    }
    return err;
}

bool mode_manager_upload_mode(void)
{
    return s_upload_mode;
}

esp_err_t mode_manager_set_upload_mode(bool enabled)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(MODE_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(nvs, MODE_KEY, enabled ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    if (err == ESP_OK) {
        s_upload_mode = enabled;
    }
    return err;
}
