#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DUCKY_OK = 0,
    DUCKY_INVALID_ARGUMENT,
    DUCKY_OUT_OF_MEMORY,
    DUCKY_PARSE_ERROR,
    DUCKY_UNSUPPORTED,
    DUCKY_IO_ERROR,
    DUCKY_LIMIT_EXCEEDED,
    DUCKY_STOPPED,
} ducky_status_t;

typedef struct {
    ducky_status_t status;
    size_t line;
    char message[128];
} ducky_result_t;

typedef struct {
    void *context;
    bool (*keyboard)(void *context, uint8_t modifiers, const uint8_t keycodes[6]);
    bool (*mouse)(void *context, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan);
    bool (*absolute_mouse)(void *context, uint8_t buttons, int16_t x, int16_t y, int8_t wheel, int8_t pan);
    bool (*consumer)(void *context, uint16_t usage);
    bool (*system)(void *context, uint8_t usage);
    void (*delay_ms)(void *context, uint32_t milliseconds);
    bool (*wait_for_button)(void *context, uint32_t timeout_ms);
    uint8_t (*keyboard_leds)(void *context);
    void (*status_led)(void *context, bool on);
    uint32_t (*random_u32)(void *context);
} ducky_io_t;

typedef struct {
    uint32_t key_press_ms;
    uint32_t button_timeout_ms;
    uint32_t lock_wait_timeout_ms;
    uint32_t max_execution_steps;
    uint16_t max_lines;
} ducky_config_t;

#define DUCKY_CONFIG_DEFAULT()                    \
    (ducky_config_t) {                            \
        .key_press_ms = 8,                        \
        .button_timeout_ms = 0,                   \
        .lock_wait_timeout_ms = 60000,            \
        .max_execution_steps = 100000,            \
        .max_lines = 8192,                        \
    }

ducky_result_t ducky_run(
    const char *script,
    size_t script_length,
    const ducky_io_t *io,
    const ducky_config_t *config);

const char *ducky_status_name(ducky_status_t status);

#ifdef __cplusplus
}
#endif
