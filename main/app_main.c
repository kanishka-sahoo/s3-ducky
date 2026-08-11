#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"
#include "ducky.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mode_manager.h"
#include "script_storage.h"
#include "usb_device.h"

#define MODE_LONG_PRESS_MS 2000

static const char *TAG = "s3_ducky";

static bool io_keyboard(void *context, uint8_t modifiers, const uint8_t keycodes[6])
{
    (void)context;
    return usb_hid_keyboard(modifiers, keycodes);
}

static bool io_mouse(
    void *context,
    uint8_t buttons,
    int8_t x,
    int8_t y,
    int8_t wheel,
    int8_t pan)
{
    (void)context;
    return usb_hid_mouse(buttons, x, y, wheel, pan);
}

static bool io_absolute_mouse(
    void *context,
    uint8_t buttons,
    int16_t x,
    int16_t y,
    int8_t wheel,
    int8_t pan)
{
    (void)context;
    return usb_hid_absolute_mouse(buttons, x, y, wheel, pan);
}

static bool io_consumer(void *context, uint16_t usage)
{
    (void)context;
    return usb_hid_consumer(usage);
}

static bool io_system(void *context, uint8_t usage)
{
    (void)context;
    return usb_hid_system(usage);
}

static void io_delay(void *context, uint32_t milliseconds)
{
    (void)context;
    vTaskDelay(pdMS_TO_TICKS(milliseconds));
}

static bool io_wait_for_button(void *context, uint32_t timeout_ms)
{
    (void)context;
    if (timeout_ms == 0) {
        (void)board_wait_button_event(MODE_LONG_PRESS_MS);
        return true;
    }
    uint32_t elapsed = 0;
    while (!board_button_pressed()) {
        if (elapsed >= timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        elapsed += 10;
    }
    (void)board_wait_button_event(MODE_LONG_PRESS_MS);
    return true;
}

static uint8_t io_keyboard_leds(void *context)
{
    (void)context;
    return usb_hid_keyboard_leds();
}

static void io_status_led(void *context, bool on)
{
    (void)context;
    board_led_set(on);
}

static uint32_t io_random(void *context)
{
    (void)context;
    return esp_random();
}

static const ducky_io_t s_ducky_io = {
    .keyboard = io_keyboard,
    .mouse = io_mouse,
    .absolute_mouse = io_absolute_mouse,
    .consumer = io_consumer,
    .system = io_system,
    .delay_ms = io_delay,
    .wait_for_button = io_wait_for_button,
    .keyboard_leds = io_keyboard_leds,
    .status_led = io_status_led,
    .random_u32 = io_random,
};

static void restart_in_mode(bool upload_mode)
{
    ESP_ERROR_CHECK(mode_manager_set_upload_mode(upload_mode));
    board_led_blink(upload_mode ? 2 : 1, 100, 100);
    /* Resetting while GPIO0 is low would enter the ROM bootloader. */
    while (board_button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

static void run_payload(void)
{
    if (!usb_device_mounted()) {
        ESP_LOGW(TAG, "USB host is not ready; payload was not run");
        board_led_blink(3, 50, 100);
        return;
    }

    char *script = NULL;
    size_t script_length = 0;
    esp_err_t err = script_storage_read_payload(&script, &script_length);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not read payload.txt: %s", esp_err_to_name(err));
        board_led_blink(4, 50, 100);
        return;
    }

    ESP_LOGI(TAG, "Running payload.txt (%u bytes)", (unsigned)script_length);
    board_led_set(true);
    ducky_config_t config = DUCKY_CONFIG_DEFAULT();
    ducky_result_t result = ducky_run(script, script_length, &s_ducky_io, &config);
    script_storage_free_payload(script);
    board_led_set(false);

    if (result.status == DUCKY_OK || result.status == DUCKY_STOPPED) {
        ESP_LOGI(TAG, "Payload finished: %s", ducky_status_name(result.status));
        board_led_blink(1, 150, 50);
    } else {
        ESP_LOGE(
            TAG,
            "Payload failed at line %u (%s): %s",
            (unsigned)result.line,
            ducky_status_name(result.status),
            result.message);
        board_led_blink(5, 50, 100);
    }
}

static void upload_mode_main(void)
{
    ESP_LOGI(TAG, "Starting script upload mode");
    esp_err_t err = script_storage_prepare_usb();
    if (err == ESP_OK) {
        err = usb_device_start_msc();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Upload mode failed to start: %s", esp_err_to_name(err));
        board_led_blink(6, 60, 60);
        /* Fall back to HID so a broken upload path cannot trap every later boot. */
        esp_err_t mode_err = mode_manager_set_upload_mode(false);
        if (mode_err != ESP_OK) {
            ESP_LOGE(TAG, "Could not recover HID mode: %s", esp_err_to_name(mode_err));
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
        return;
    }
    board_led_blink(3, 80, 80);
    ESP_LOGI(TAG, "Safely eject the script drive, then long-press BOOT to enter HID mode");

    while (true) {
        board_button_event_t event = board_wait_button_event(MODE_LONG_PRESS_MS);
        if (event == BOARD_BUTTON_LONG_PRESS) {
            restart_in_mode(false);
        }
    }
}

static void hid_mode_main(void)
{
    ESP_LOGI(TAG, "Starting HID mode");
    ESP_ERROR_CHECK(script_storage_mount_app());
    ESP_ERROR_CHECK(script_storage_ensure_defaults());
    ESP_ERROR_CHECK(usb_device_start_hid());
    if (usb_device_wait_until_mounted(10000)) {
        board_led_blink(1, 100, 50);
    } else {
        ESP_LOGW(TAG, "No USB host mounted within 10 seconds");
    }

    ESP_LOGI(TAG, "Short-press BOOT to run payload.txt; long-press for upload mode");
    while (true) {
        board_button_event_t event = board_wait_button_event(MODE_LONG_PRESS_MS);
        if (event == BOARD_BUTTON_LONG_PRESS) {
            restart_in_mode(true);
        } else {
            run_payload();
        }
    }
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "s3-ducky %s (%s)", app->version, app->idf_ver);

    ESP_ERROR_CHECK(board_init());
    ESP_ERROR_CHECK(mode_manager_init());

    if (mode_manager_upload_mode()) {
        upload_mode_main();
    } else {
        hid_mode_main();
    }
}
