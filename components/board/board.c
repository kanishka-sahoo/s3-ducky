#include "board.h"

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

esp_err_t board_init(void)
{
    const gpio_config_t output = {
        .pin_bit_mask = BIT64(XIAO_USER_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&output);
    if (err != ESP_OK) {
        return err;
    }

    const gpio_config_t input = {
        .pin_bit_mask = BIT64(XIAO_BOOT_BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&input);
    board_led_set(false);
    return err;
}

void board_led_set(bool on)
{
    /* The XIAO sinks current through GPIO21, so a low level turns the LED on. */
    gpio_set_level(XIAO_USER_LED_GPIO, on ? 0 : 1);
}

void board_led_blink(unsigned count, uint32_t on_ms, uint32_t off_ms)
{
    for (unsigned i = 0; i < count; ++i) {
        board_led_set(true);
        vTaskDelay(pdMS_TO_TICKS(on_ms));
        board_led_set(false);
        vTaskDelay(pdMS_TO_TICKS(off_ms));
    }
}

bool board_button_pressed(void)
{
    return gpio_get_level(XIAO_BOOT_BUTTON_GPIO) == 0;
}

board_button_event_t board_wait_button_event(uint32_t long_press_ms)
{
    while (!board_button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    /* Waiting through the release keeps GPIO bounce from becoming a second event. */
    vTaskDelay(pdMS_TO_TICKS(25));
    TickType_t started = xTaskGetTickCount();
    while (board_button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    vTaskDelay(pdMS_TO_TICKS(25));

    uint32_t elapsed_ms = (uint32_t)((xTaskGetTickCount() - started) * portTICK_PERIOD_MS);
    return elapsed_ms >= long_press_ms ? BOARD_BUTTON_LONG_PRESS : BOARD_BUTTON_SHORT_PRESS;
}
