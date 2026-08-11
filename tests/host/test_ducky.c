#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ducky.h"

typedef struct {
    char typed[512];
    size_t typed_length;
    uint32_t delayed_ms;
    unsigned keyboard_reports;
    unsigned mouse_reports;
    unsigned absolute_mouse_reports;
    unsigned consumer_reports;
    unsigned system_reports;
    bool button_result;
    uint8_t keyboard_leds;
    uint8_t keyboard_leds_after_delay;
    uint32_t led_change_after_ms;
    int8_t last_mouse_x;
    int8_t last_mouse_y;
} mock_t;

static void fail(const char *test, const char *message)
{
    fprintf(stderr, "FAIL %s: %s\n", test, message);
    exit(1);
}

#define CHECK(test, condition, message) do { if (!(condition)) fail((test), (message)); } while (0)

static char decode_key(uint8_t modifier, uint8_t key)
{
    bool shift = (modifier & (1U << 1)) != 0;
    if (key >= 0x04 && key <= 0x1D) {
        return (char)((shift ? 'A' : 'a') + key - 0x04);
    }
    if (key >= 0x1E && key <= 0x26) {
        static const char normal[] = "123456789";
        static const char shifted[] = "!@#$%^&*(";
        return shift ? shifted[key - 0x1E] : normal[key - 0x1E];
    }
    if (key == 0x27) return shift ? ')' : '0';
    if (key == 0x28) return '\n';
    if (key == 0x2C) return ' ';
    return '\0';
}

static bool mock_keyboard(void *context, uint8_t modifiers, const uint8_t keycodes[6])
{
    mock_t *mock = context;
    ++mock->keyboard_reports;
    unsigned keys = 0;
    uint8_t only_key = 0;
    for (size_t i = 0; i < 6; ++i) {
        if (keycodes[i] != 0) {
            ++keys;
            only_key = keycodes[i];
        }
    }
    if (keys == 1 && (modifiers & (uint8_t)~(1U << 1)) == 0) {
        char character = decode_key(modifiers, only_key);
        if (character != '\0' && mock->typed_length + 1 < sizeof(mock->typed)) {
            mock->typed[mock->typed_length++] = character;
            mock->typed[mock->typed_length] = '\0';
        }
    }
    return true;
}

static bool mock_mouse(
    void *context,
    uint8_t buttons,
    int8_t x,
    int8_t y,
    int8_t wheel,
    int8_t pan)
{
    (void)buttons;
    (void)wheel;
    (void)pan;
    mock_t *mock = context;
    ++mock->mouse_reports;
    mock->last_mouse_x = x;
    mock->last_mouse_y = y;
    return true;
}

static bool mock_absolute_mouse(
    void *context,
    uint8_t buttons,
    int16_t x,
    int16_t y,
    int8_t wheel,
    int8_t pan)
{
    (void)buttons;
    (void)x;
    (void)y;
    (void)wheel;
    (void)pan;
    ++((mock_t *)context)->absolute_mouse_reports;
    return true;
}

static bool mock_consumer(void *context, uint16_t usage)
{
    (void)usage;
    ++((mock_t *)context)->consumer_reports;
    return true;
}

static bool mock_system(void *context, uint8_t usage)
{
    (void)usage;
    ++((mock_t *)context)->system_reports;
    return true;
}

static void mock_delay(void *context, uint32_t milliseconds)
{
    mock_t *mock = context;
    mock->delayed_ms += milliseconds;
    if (mock->led_change_after_ms != 0 && mock->delayed_ms >= mock->led_change_after_ms) {
        mock->keyboard_leds = mock->keyboard_leds_after_delay;
    }
}

static bool mock_button(void *context, uint32_t timeout_ms)
{
    (void)timeout_ms;
    return ((mock_t *)context)->button_result;
}

static uint8_t mock_leds(void *context)
{
    return ((mock_t *)context)->keyboard_leds;
}

static uint32_t mock_random(void *context)
{
    (void)context;
    return 42;
}

static ducky_result_t run(mock_t *mock, const char *script)
{
    const ducky_io_t io = {
        .context = mock,
        .keyboard = mock_keyboard,
        .mouse = mock_mouse,
        .absolute_mouse = mock_absolute_mouse,
        .consumer = mock_consumer,
        .system = mock_system,
        .delay_ms = mock_delay,
        .wait_for_button = mock_button,
        .keyboard_leds = mock_leds,
        .random_u32 = mock_random,
    };
    ducky_config_t config = DUCKY_CONFIG_DEFAULT();
    config.key_press_ms = 1;
    config.lock_wait_timeout_ms = 10;
    return ducky_run(script, strlen(script), &io, &config);
}

static void test_text_repeat_and_hid(void)
{
    const char *name = "text_repeat_and_hid";
    mock_t mock = {0};
    const char script[] =
        "REM comments are ignored\n"
        "DEFAULT_DELAY 2\n"
        "STRING Ab!\n"
        "REPEAT 1\n"
        "CTRL ALT DELETE\n"
        "MOUSE_MOVE 10 -20\n"
        "MOUSE_CLICK LEFT\n"
        "MOUSE_ABSOLUTE 100 200\n"
        "MEDIA_VOLUME_UP\n"
        "SYSTEM_SLEEP\n";
    ducky_result_t result = run(&mock, script);
    CHECK(name, result.status == DUCKY_OK, result.message);
    CHECK(name, strcmp(mock.typed, "Ab!Ab!") == 0, "STRING or REPEAT output mismatch");
    CHECK(name, mock.mouse_reports >= 4, "relative mouse reports missing");
    CHECK(name, mock.absolute_mouse_reports == 1, "absolute mouse report missing");
    CHECK(name, mock.consumer_reports == 2, "consumer press/release missing");
    CHECK(name, mock.system_reports == 2, "system press/release missing");
}

static void test_variables_conditions_loops(void)
{
    const char *name = "variables_conditions_loops";
    mock_t mock = {0};
    const char script[] =
        "VAR $COUNT = 0\n"
        "WHILE ($COUNT < 3)\n"
        "  STRING x\n"
        "  $COUNT = ($COUNT + 1)\n"
        "END_WHILE\n"
        "IF ($COUNT == 3) THEN\n"
        "  STRING y\n"
        "ELSE\n"
        "  STRING z\n"
        "END_IF\n";
    ducky_result_t result = run(&mock, script);
    CHECK(name, result.status == DUCKY_OK, result.message);
    CHECK(name, strcmp(mock.typed, "xxxy") == 0, "loop/IF output mismatch");
}

static void test_functions_and_button_block(void)
{
    const char *name = "functions_and_button_block";
    mock_t mock = {.button_result = true};
    const char script[] =
        "FUNCTION FIVE()\n"
        "  RETURN (2 + 3)\n"
        "END_FUNCTION\n"
        "BUTTON_DEF\n"
        "  STRING b\n"
        "END_BUTTON\n"
        "IF (FIVE() == 5) THEN\n"
        "  STRING f\n"
        "END_IF\n"
        "WAIT_FOR_BUTTON_PRESS\n";
    ducky_result_t result = run(&mock, script);
    CHECK(name, result.status == DUCKY_OK, result.message);
    CHECK(name, strcmp(mock.typed, "fb") == 0, "function or button block output mismatch");
}

static void test_constants_blocks_and_internals(void)
{
    const char *name = "constants_blocks_and_internals";
    mock_t mock = {0};
    const char script[] =
        "DEFINE #TEXT hi\n"
        "DEFINE #WAIT 2\n"
        "VAR $POWER = (2 ^ 3)\n"
        "$_RANDOM_MIN = 7\n"
        "$_RANDOM_MAX = 7\n"
        "DELAY #WAIT\n"
        "STRING #TEXT\n"
        "STRINGLN\n"
        "  a\n"
        "  b\n"
        "END_STRINGLN\n"
        "STRING $POWER\n"
        "INJECT_MOD GUI\n"
        "RESET\n";
    ducky_result_t result = run(&mock, script);
    CHECK(name, result.status == DUCKY_OK, result.message);
    CHECK(name, strcmp(mock.typed, "hia\nb\n8") == 0, "constant, block, or exponent output mismatch");
}

static void test_errors_release_reports(void)
{
    const char *name = "errors_release_reports";
    mock_t mock = {0};
    ducky_result_t result = run(&mock, "STRING ok\nNOT_A_REAL_KEY\n");
    CHECK(name, result.status == DUCKY_PARSE_ERROR, "unknown key should fail parsing");
    CHECK(name, result.line == 2, "error line should be reported");
    CHECK(name, mock.keyboard_reports > 0, "final release report missing");
}

static void test_lock_change_wait(void)
{
    const char *name = "lock_change_wait";
    mock_t mock = {
        .keyboard_leds_after_delay = 1U << 1,
        .led_change_after_ms = 5,
    };
    ducky_result_t result = run(&mock, "WAIT_FOR_CAPS_CHANGE\nWAIT_FOR_CAPS_ON\n");
    CHECK(name, result.status == DUCKY_OK, result.message);
    CHECK(name, mock.keyboard_leds == (1U << 1), "caps-lock feedback did not change");
}

int main(void)
{
    test_text_repeat_and_hid();
    test_variables_conditions_loops();
    test_functions_and_button_block();
    test_constants_blocks_and_internals();
    test_errors_release_reports();
    test_lock_change_wait();
    puts("All DuckyScript host tests passed.");
    return 0;
}
