#include "usb_device.h"

#include <stdio.h>
#include <string.h>

#include "class/hid/hid_device.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"

#define HID_ENDPOINT_ADDRESS 0x81
#define MSC_ENDPOINT_OUT 0x01
#define MSC_ENDPOINT_IN 0x81
#define USB_POLL_INTERVAL_MS 2
#define USB_READY_TIMEOUT_MS 1000

#define HID_CONFIG_TOTAL_LENGTH (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
#define MSC_CONFIG_TOTAL_LENGTH (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)

static volatile uint8_t s_keyboard_leds;
static char s_serial[13] = "000000000000";

static const uint8_t s_hid_report_descriptor[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(USB_HID_REPORT_KEYBOARD)),
    TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(USB_HID_REPORT_MOUSE)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(USB_HID_REPORT_CONSUMER)),
    TUD_HID_REPORT_DESC_SYSTEM_CONTROL(HID_REPORT_ID(USB_HID_REPORT_SYSTEM)),
    TUD_HID_REPORT_DESC_ABSMOUSE(HID_REPORT_ID(USB_HID_REPORT_ABSOLUTE_MOUSE)),
};

static const tusb_desc_device_t s_hid_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_UNSPECIFIED,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,
    .idProduct = 0x4010,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const tusb_desc_device_t s_msc_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_UNSPECIFIED,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,
    .idProduct = 0x4011,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const uint8_t s_hid_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(
        1,
        1,
        0,
        HID_CONFIG_TOTAL_LENGTH,
        0,
        100),
    TUD_HID_DESCRIPTOR(
        0,
        4,
        HID_ITF_PROTOCOL_NONE,
        sizeof(s_hid_report_descriptor),
        HID_ENDPOINT_ADDRESS,
        16,
        USB_POLL_INTERVAL_MS),
};

static const uint8_t s_msc_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(
        1,
        1,
        0,
        MSC_CONFIG_TOTAL_LENGTH,
        0,
        100),
    TUD_MSC_DESCRIPTOR(0, 4, MSC_ENDPOINT_OUT, MSC_ENDPOINT_IN, 64),
};

static const char *s_hid_strings[] = {
    (const char[]){0x09, 0x04},
    "s3-ducky",
    "XIAO ESP32-S3 HID v" PROJECT_VER,
    s_serial,
    "Keyboard, mouse and controls",
};

static const char *s_msc_strings[] = {
    (const char[]){0x09, 0x04},
    "s3-ducky",
    "S3 DUCKY SCRIPT DRIVE v" PROJECT_VER,
    s_serial,
    "Script storage",
};

static void initialize_serial(void)
{
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(
            s_serial,
            sizeof(s_serial),
            "%02X%02X%02X%02X%02X%02X",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

static esp_err_t start_with_descriptors(
    const tusb_desc_device_t *device,
    const uint8_t *configuration,
    const char **strings,
    size_t string_count)
{
    initialize_serial();
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG();
    config.descriptor.device = device;
    config.descriptor.full_speed_config = configuration;
    config.descriptor.string = strings;
    config.descriptor.string_count = (int)string_count;
    return tinyusb_driver_install(&config);
}

esp_err_t usb_device_start_hid(void)
{
    return start_with_descriptors(
        &s_hid_device_descriptor,
        s_hid_configuration_descriptor,
        s_hid_strings,
        sizeof(s_hid_strings) / sizeof(s_hid_strings[0]));
}

esp_err_t usb_device_start_msc(void)
{
    return start_with_descriptors(
        &s_msc_device_descriptor,
        s_msc_configuration_descriptor,
        s_msc_strings,
        sizeof(s_msc_strings) / sizeof(s_msc_strings[0]));
}

bool usb_device_mounted(void)
{
    return tud_mounted();
}

bool usb_device_wait_until_mounted(uint32_t timeout_ms)
{
    TickType_t started = xTaskGetTickCount();
    while (!tud_mounted()) {
        if ((xTaskGetTickCount() - started) * portTICK_PERIOD_MS >= timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

static bool wait_hid_ready(void)
{
    TickType_t started = xTaskGetTickCount();
    while (!tud_hid_ready()) {
        if (!tud_mounted() ||
            (xTaskGetTickCount() - started) * portTICK_PERIOD_MS >= USB_READY_TIMEOUT_MS) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return true;
}

bool usb_hid_keyboard(uint8_t modifiers, const uint8_t keycodes[6])
{
    return wait_hid_ready() &&
           tud_hid_keyboard_report(USB_HID_REPORT_KEYBOARD, modifiers, keycodes);
}

bool usb_hid_mouse(uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan)
{
    return wait_hid_ready() &&
           tud_hid_mouse_report(USB_HID_REPORT_MOUSE, buttons, x, y, wheel, pan);
}

bool usb_hid_absolute_mouse(uint8_t buttons, int16_t x, int16_t y, int8_t wheel, int8_t pan)
{
    return wait_hid_ready() &&
           tud_hid_abs_mouse_report(USB_HID_REPORT_ABSOLUTE_MOUSE, buttons, x, y, wheel, pan);
}

bool usb_hid_consumer(uint16_t usage)
{
    return wait_hid_ready() &&
           tud_hid_report(USB_HID_REPORT_CONSUMER, &usage, sizeof(usage));
}

bool usb_hid_system(uint8_t usage)
{
    return wait_hid_ready() &&
           tud_hid_report(USB_HID_REPORT_SYSTEM, &usage, sizeof(usage));
}

uint8_t usb_hid_keyboard_leds(void)
{
    return s_keyboard_leds;
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_hid_report_descriptor;
}

uint16_t tud_hid_get_report_cb(
    uint8_t instance,
    uint8_t report_id,
    hid_report_type_t report_type,
    uint8_t *buffer,
    uint16_t requested_length)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)requested_length;
    return 0;
}

void tud_hid_set_report_cb(
    uint8_t instance,
    uint8_t report_id,
    hid_report_type_t report_type,
    uint8_t const *buffer,
    uint16_t buffer_size)
{
    (void)instance;
    if (report_type == HID_REPORT_TYPE_OUTPUT &&
        report_id == USB_HID_REPORT_KEYBOARD &&
        buffer != NULL && buffer_size >= 1) {
        s_keyboard_leds = buffer[0];
    }
}
