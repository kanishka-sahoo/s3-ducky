#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    USB_HID_REPORT_KEYBOARD = 1,
    USB_HID_REPORT_MOUSE,
    USB_HID_REPORT_CONSUMER,
    USB_HID_REPORT_SYSTEM,
    USB_HID_REPORT_ABSOLUTE_MOUSE,
};

enum {
    USB_KEYBOARD_LED_NUM_LOCK = 1U << 0,
    USB_KEYBOARD_LED_CAPS_LOCK = 1U << 1,
    USB_KEYBOARD_LED_SCROLL_LOCK = 1U << 2,
};

esp_err_t usb_device_start_hid(void);
esp_err_t usb_device_start_msc(void);
bool usb_device_mounted(void);
bool usb_device_wait_until_mounted(uint32_t timeout_ms);

bool usb_hid_keyboard(uint8_t modifiers, const uint8_t keycodes[6]);
bool usb_hid_mouse(uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan);
bool usb_hid_absolute_mouse(uint8_t buttons, int16_t x, int16_t y, int8_t wheel, int8_t pan);
bool usb_hid_consumer(uint16_t usage);
bool usb_hid_system(uint8_t usage);
uint8_t usb_hid_keyboard_leds(void);

#ifdef __cplusplus
}
#endif
