#include "script_storage.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "tinyusb_msc.h"
#include "wear_levelling.h"

#define STORAGE_PARTITION_LABEL "scripts"
#define STORAGE_VOLUME_LABEL "S3 DUCKY"

static const char *TAG = "script_storage";
static wl_handle_t s_wl_handle = WL_INVALID_HANDLE;
static tinyusb_msc_storage_handle_t s_msc_storage;

static const char s_readme[] =
    "S3 Ducky script drive\r\n"
    "=====================\r\n\r\n"
    "1. Edit payload.txt.\r\n"
    "2. Save it and safely eject this drive.\r\n"
    "3. Hold BOOT for two seconds to restart in HID mode.\r\n"
    "4. Press BOOT once when you are ready to run the script.\r\n\r\n"
    "Hold BOOT for two seconds in HID mode to come back to this drive.\r\n"
    "Only use it on computers you own or have permission to test.\r\n";

static const char s_sample_payload[] =
    "REM Starter payload: this only types into the focused window.\r\n"
    "DEFAULT_DELAY 25\r\n"
    "STRINGLN Hello from the XIAO ESP32-S3.\r\n";

static esp_err_t write_if_missing(const char *path, const char *contents)
{
    struct stat info;
    if (stat(path, &info) == 0) {
        return ESP_OK;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not create %s: %s", path, strerror(errno));
        return ESP_FAIL;
    }
    size_t size = strlen(contents);
    bool ok = fwrite(contents, 1, size, file) == size;
    ok = fclose(file) == 0 && ok;
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t ensure_volume_label(void)
{
    char current_label[12] = {0};
    FRESULT result = f_getlabel("", current_label, NULL);
    if (result != FR_OK) {
        ESP_LOGE(TAG, "Could not read script drive label: %d", (int)result);
        return ESP_FAIL;
    }
    if (strcmp(current_label, STORAGE_VOLUME_LABEL) == 0) {
        return ESP_OK;
    }

    result = f_setlabel(STORAGE_VOLUME_LABEL);
    if (result != FR_OK) {
        ESP_LOGE(TAG, "Could not set script drive label: %d", (int)result);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t script_storage_mount_app(void)
{
    const esp_vfs_fat_mount_config_t config = {
        .format_if_mount_failed = true,
        .max_files = 5,
        .allocation_unit_size = 4096,
    };
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(
        SCRIPT_STORAGE_BASE_PATH,
        STORAGE_PARTITION_LABEL,
        &config,
        &s_wl_handle);
    if (err != ESP_OK) {
        return err;
    }
    return ensure_volume_label();
}

esp_err_t script_storage_prepare_usb(void)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA,
        ESP_PARTITION_SUBTYPE_DATA_FAT,
        STORAGE_PARTITION_LABEL);
    if (partition == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = wl_mount(partition, &s_wl_handle);
    if (err != ESP_OK) {
        return err;
    }

    const tinyusb_msc_storage_config_t config = {
        .medium.wl_handle = s_wl_handle,
        .fat_fs = {
            .base_path = SCRIPT_STORAGE_BASE_PATH,
            .config = {
                .format_if_mount_failed = true,
                .max_files = 5,
                .allocation_unit_size = 4096,
            },
            .do_not_format = false,
            .format_flags = 0,
        },
        /* USB cannot see a new volume until the app has formatted and seeded it. */
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_APP,
    };
    err = tinyusb_msc_new_storage_spiflash(&config, &s_msc_storage);
    if (err != ESP_OK) {
        return err;
    }
    err = ensure_volume_label();
    if (err != ESP_OK) {
        return err;
    }
    err = script_storage_ensure_defaults();
    if (err != ESP_OK) {
        return err;
    }
    return tinyusb_msc_set_storage_mount_point(
        s_msc_storage,
        TINYUSB_MSC_STORAGE_MOUNT_USB);
}

esp_err_t script_storage_ensure_defaults(void)
{
    esp_err_t err = write_if_missing(SCRIPT_STORAGE_BASE_PATH "/README.txt", s_readme);
    if (err != ESP_OK) {
        return err;
    }
    return write_if_missing(SCRIPT_STORAGE_PAYLOAD_PATH, s_sample_payload);
}

esp_err_t script_storage_read_payload(char **script, size_t *length)
{
    if (script == NULL || length == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *script = NULL;
    *length = 0;

    FILE *file = fopen(SCRIPT_STORAGE_PAYLOAD_PATH, "rb");
    if (file == NULL) {
        return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return ESP_FAIL;
    }
    long file_size = ftell(file);
    if (file_size < 0 || (unsigned long)file_size > SCRIPT_STORAGE_MAX_SCRIPT_SIZE) {
        fclose(file);
        return file_size < 0 ? ESP_FAIL : ESP_ERR_INVALID_SIZE;
    }
    rewind(file);

    char *buffer = heap_caps_malloc((size_t)file_size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buffer == NULL) {
        buffer = malloc((size_t)file_size + 1);
    }
    if (buffer == NULL) {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }

    size_t got = fread(buffer, 1, (size_t)file_size, file);
    bool close_ok = fclose(file) == 0;
    if (got != (size_t)file_size || !close_ok) {
        free(buffer);
        return ESP_FAIL;
    }
    buffer[got] = '\0';
    *script = buffer;
    *length = got;
    return ESP_OK;
}

void script_storage_free_payload(char *script)
{
    free(script);
}
