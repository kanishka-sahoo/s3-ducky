#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XIAO_BOOT_BUTTON_GPIO 0
#define XIAO_USER_LED_GPIO 21

typedef enum {
    BOARD_BUTTON_SHORT_PRESS,
    BOARD_BUTTON_LONG_PRESS,
} board_button_event_t;

esp_err_t board_init(void);
void board_led_set(bool on);
void board_led_blink(unsigned count, uint32_t on_ms, uint32_t off_ms);
bool board_button_pressed(void);
board_button_event_t board_wait_button_event(uint32_t long_press_ms);

#ifdef __cplusplus
}
#endif
