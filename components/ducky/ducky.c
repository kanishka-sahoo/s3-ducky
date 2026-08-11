#include "ducky.h"

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ducky_hid_codes.h"
#include "ducky_keymap.h"

#define DUCKY_MAX_VARIABLES 64
#define DUCKY_MAX_CONSTANTS 32
#define DUCKY_MAX_FUNCTIONS 32
#define DUCKY_MAX_NAME 31
#define DUCKY_MAX_CALL_DEPTH 16

typedef struct {
    const char *data;
    size_t length;
} slice_t;

typedef struct {
    char name[DUCKY_MAX_NAME + 1];
    int64_t value;
    bool read_only;
} variable_t;

typedef struct {
    char name[DUCKY_MAX_NAME + 1];
    slice_t replacement;
} constant_t;

typedef struct {
    char name[DUCKY_MAX_NAME + 1];
    size_t first_line;
    size_t end_line;
} function_t;

typedef enum {
    RUN_FINISHED,
    RUN_RETURNED,
    RUN_STOPPED,
    RUN_FAILED,
} run_outcome_t;

typedef struct runtime runtime_t;

struct runtime {
    const char *script;
    size_t script_length;
    size_t *line_offsets;
    size_t line_count;
    const ducky_io_t *io;
    ducky_config_t config;
    ducky_result_t result;

    uint32_t default_delay_ms;
    uint8_t held_modifiers;
    uint8_t held_keys[6];
    uint8_t mouse_buttons;
    uint8_t saved_lock_state;
    bool lock_state_saved;
    bool button_enabled;
    bool button_push_received;

    variable_t variables[DUCKY_MAX_VARIABLES];
    size_t variable_count;
    constant_t constants[DUCKY_MAX_CONSTANTS];
    size_t constant_count;
    function_t functions[DUCKY_MAX_FUNCTIONS];
    size_t function_count;
    size_t button_first_line;
    size_t button_end_line;

    uint32_t execution_steps;
    unsigned call_depth;
    uint32_t fallback_random;
    uint16_t random_min;
    uint16_t random_max;
    uint16_t jitter_max;
    uint16_t button_debounce_ms;
    bool jitter_enabled;
    bool system_leds_enabled;
};

typedef struct {
    runtime_t *runtime;
    slice_t input;
    size_t position;
    size_t source_line;
    bool ok;
} expression_parser_t;

static run_outcome_t run_range(
    runtime_t *runtime,
    size_t first_line,
    size_t end_line,
    bool is_function,
    int64_t *return_value);

static slice_t trim(slice_t value)
{
    while (value.length > 0 && isspace((unsigned char)value.data[0])) {
        ++value.data;
        --value.length;
    }
    while (value.length > 0 && isspace((unsigned char)value.data[value.length - 1])) {
        --value.length;
    }
    return value;
}

static bool equal_case(slice_t value, const char *text)
{
    size_t length = strlen(text);
    if (value.length != length) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        if (toupper((unsigned char)value.data[i]) != toupper((unsigned char)text[i])) {
            return false;
        }
    }
    return true;
}

static slice_t first_word(slice_t line, slice_t *arguments)
{
    line = trim(line);
    size_t length = 0;
    while (length < line.length && !isspace((unsigned char)line.data[length])) {
        ++length;
    }
    slice_t word = {line.data, length};
    slice_t rest = {line.data + length, line.length - length};
    if (arguments != NULL) {
        *arguments = trim(rest);
    }
    return word;
}

static slice_t get_line(const runtime_t *runtime, size_t line_number)
{
    if (line_number >= runtime->line_count) {
        return (slice_t){0};
    }
    size_t start = runtime->line_offsets[line_number];
    size_t end = runtime->line_offsets[line_number + 1];
    if (end > start && runtime->script[end - 1] == '\n') {
        --end;
    }
    if (end > start && runtime->script[end - 1] == '\r') {
        --end;
    }
    return trim((slice_t){runtime->script + start, end - start});
}

static void set_error(runtime_t *runtime, ducky_status_t status, size_t line, const char *message)
{
    if (runtime->result.status != DUCKY_OK) {
        return;
    }
    runtime->result.status = status;
    runtime->result.line = line + 1;
    snprintf(runtime->result.message, sizeof(runtime->result.message), "%s", message);
}

static void set_error_word(
    runtime_t *runtime,
    ducky_status_t status,
    size_t line,
    const char *prefix,
    slice_t word)
{
    if (runtime->result.status != DUCKY_OK) {
        return;
    }
    runtime->result.status = status;
    runtime->result.line = line + 1;
    snprintf(
        runtime->result.message,
        sizeof(runtime->result.message),
        "%s%.*s",
        prefix,
        (int)(word.length > 60 ? 60 : word.length),
        word.data);
}

static void delay_ms(runtime_t *runtime, uint32_t milliseconds)
{
    if (runtime->io->delay_ms != NULL && milliseconds > 0) {
        runtime->io->delay_ms(runtime->io->context, milliseconds);
    }
}

static uint32_t random_u32(runtime_t *runtime)
{
    if (runtime->io->random_u32 != NULL) {
        return runtime->io->random_u32(runtime->io->context);
    }
    /* xorshift32 gives deterministic host tests and a no-dependency fallback. */
    uint32_t value = runtime->fallback_random;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    runtime->fallback_random = value;
    return value;
}

static int variable_index(runtime_t *runtime, slice_t name)
{
    for (size_t i = 0; i < runtime->variable_count; ++i) {
        size_t existing_length = strlen(runtime->variables[i].name);
        if (name.length == existing_length &&
            memcmp(name.data, runtime->variables[i].name, name.length) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int constant_index(runtime_t *runtime, slice_t name)
{
    for (size_t i = 0; i < runtime->constant_count; ++i) {
        size_t existing_length = strlen(runtime->constants[i].name);
        if (name.length == existing_length &&
            memcmp(name.data, runtime->constants[i].name, name.length) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool valid_name(slice_t name, char prefix)
{
    if (name.length < 2 || name.length > DUCKY_MAX_NAME || name.data[0] != prefix) {
        return false;
    }
    if (!(isalpha((unsigned char)name.data[1]) || name.data[1] == '_')) {
        return false;
    }
    for (size_t i = 2; i < name.length; ++i) {
        if (!(isalnum((unsigned char)name.data[i]) || name.data[i] == '_')) {
            return false;
        }
    }
    return true;
}

static bool set_variable(
    runtime_t *runtime,
    slice_t name,
    int64_t value,
    bool define,
    bool read_only,
    size_t line)
{
    if (value < 0 || value > UINT16_MAX) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "Variable value must be 0-65535");
        return false;
    }
    int index = variable_index(runtime, name);
    if (index >= 0) {
        if (define) {
            set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Variable already defined: ", name);
            return false;
        }
        if (runtime->variables[index].read_only) {
            set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Cannot assign constant: ", name);
            return false;
        }
        runtime->variables[index].value = value;
        return true;
    }
    if (!define) {
        set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Undefined variable: ", name);
        return false;
    }
    if (runtime->variable_count == DUCKY_MAX_VARIABLES) {
        set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Too many variables");
        return false;
    }
    variable_t *variable = &runtime->variables[runtime->variable_count++];
    memcpy(variable->name, name.data, name.length);
    variable->name[name.length] = '\0';
    variable->value = value;
    variable->read_only = read_only;
    return true;
}

static bool define_constant(runtime_t *runtime, slice_t definition, size_t line)
{
    definition = trim(definition);
    size_t name_length = 0;
    while (name_length < definition.length &&
           (isalnum((unsigned char)definition.data[name_length]) ||
            definition.data[name_length] == '_' || definition.data[name_length] == '#')) {
        ++name_length;
    }
    slice_t name = {definition.data, name_length};
    slice_t replacement = trim((slice_t){
        definition.data + name_length,
        definition.length - name_length,
    });
    if (!valid_name(name, '#') || replacement.length == 0) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "DEFINE requires '#NAME replacement'");
        return false;
    }
    if (constant_index(runtime, name) >= 0) {
        set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Constant already defined: ", name);
        return false;
    }
    if (runtime->constant_count == DUCKY_MAX_CONSTANTS) {
        set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Too many constants");
        return false;
    }
    constant_t *constant = &runtime->constants[runtime->constant_count++];
    memcpy(constant->name, name.data, name.length);
    constant->name[name.length] = '\0';
    constant->replacement = replacement;
    return true;
}

static bool set_internal_variable(runtime_t *runtime, slice_t name, int64_t value, size_t line)
{
    if (value < 0 || value > UINT16_MAX) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "Internal variable value must be 0-65535");
        return false;
    }
    if (equal_case(name, "$_BUTTON_PUSH_RECEIVED")) {
        runtime->button_push_received = value != 0;
    } else if (equal_case(name, "$_BUTTON_ENABLED")) {
        runtime->button_enabled = value != 0;
    } else if (equal_case(name, "$_BUTTON_TIMEOUT")) {
        runtime->button_debounce_ms = (uint16_t)value;
    } else if (equal_case(name, "$_RANDOM_MIN")) {
        runtime->random_min = (uint16_t)value;
    } else if (equal_case(name, "$_RANDOM_MAX")) {
        runtime->random_max = (uint16_t)value;
    } else if (equal_case(name, "$_JITTER_ENABLED")) {
        runtime->jitter_enabled = value != 0;
    } else if (equal_case(name, "$_JITTER_MAX")) {
        runtime->jitter_max = (uint16_t)value;
    } else if (equal_case(name, "$_SYSTEM_LEDS_ENABLED")) {
        runtime->system_leds_enabled = value != 0;
    } else {
        set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Unknown or read-only internal variable: ", name);
        return false;
    }
    return true;
}

static void expression_skip_space(expression_parser_t *parser)
{
    while (parser->position < parser->input.length &&
           isspace((unsigned char)parser->input.data[parser->position])) {
        ++parser->position;
    }
}

static bool expression_match(expression_parser_t *parser, const char *text)
{
    expression_skip_space(parser);
    size_t length = strlen(text);
    if (parser->position + length > parser->input.length ||
        memcmp(parser->input.data + parser->position, text, length) != 0) {
        return false;
    }
    parser->position += length;
    return true;
}

static bool expression_match_keyword(expression_parser_t *parser, const char *text)
{
    expression_skip_space(parser);
    size_t length = strlen(text);
    if (parser->position + length > parser->input.length) {
        return false;
    }
    slice_t candidate = {parser->input.data + parser->position, length};
    if (!equal_case(candidate, text)) {
        return false;
    }
    size_t after = parser->position + length;
    if (after < parser->input.length &&
        (isalnum((unsigned char)parser->input.data[after]) || parser->input.data[after] == '_')) {
        return false;
    }
    parser->position = after;
    return true;
}

static function_t *find_function(runtime_t *runtime, slice_t name)
{
    for (size_t i = 0; i < runtime->function_count; ++i) {
        size_t length = strlen(runtime->functions[i].name);
        if (name.length == length && memcmp(name.data, runtime->functions[i].name, length) == 0) {
            return &runtime->functions[i];
        }
    }
    return NULL;
}

static bool run_function(runtime_t *runtime, function_t *function, int64_t *value)
{
    if (runtime->call_depth >= DUCKY_MAX_CALL_DEPTH) {
        set_error(runtime, DUCKY_LIMIT_EXCEEDED, function->first_line, "Function call depth exceeded");
        return false;
    }
    ++runtime->call_depth;
    *value = 0;
    run_outcome_t outcome = run_range(
        runtime,
        function->first_line + 1,
        function->end_line,
        true,
        value);
    --runtime->call_depth;
    return outcome == RUN_FINISHED || outcome == RUN_RETURNED;
}

static int64_t expression_parse_or(expression_parser_t *parser);

static int64_t expression_internal_variable(runtime_t *runtime, slice_t name, bool *found)
{
    *found = true;
    uint8_t leds = runtime->io->keyboard_leds != NULL
        ? runtime->io->keyboard_leds(runtime->io->context)
        : 0;
    if (equal_case(name, "$_CAPSLOCK_ON")) {
        return (leds & DUCKY_LED_CAPS_LOCK) != 0;
    }
    if (equal_case(name, "$_NUMLOCK_ON")) {
        return (leds & DUCKY_LED_NUM_LOCK) != 0;
    }
    if (equal_case(name, "$_SCROLLLOCK_ON")) {
        return (leds & DUCKY_LED_SCROLL_LOCK) != 0;
    }
    if (equal_case(name, "$_BUTTON_ENABLED")) {
        return runtime->button_enabled;
    }
    if (equal_case(name, "$_BUTTON_PUSH_RECEIVED")) {
        return runtime->button_push_received;
    }
    if (equal_case(name, "$_BUTTON_USER_DEFINED")) {
        return runtime->button_first_line != SIZE_MAX;
    }
    if (equal_case(name, "$_BUTTON_TIMEOUT")) {
        return runtime->button_debounce_ms;
    }
    if (equal_case(name, "$_RANDOM_MIN")) {
        return runtime->random_min;
    }
    if (equal_case(name, "$_RANDOM_MAX")) {
        return runtime->random_max;
    }
    if (equal_case(name, "$_JITTER_ENABLED")) {
        return runtime->jitter_enabled;
    }
    if (equal_case(name, "$_JITTER_MAX")) {
        return runtime->jitter_max;
    }
    if (equal_case(name, "$_SYSTEM_LEDS_ENABLED")) {
        return runtime->system_leds_enabled;
    }
    if (equal_case(name, "$_CURRENT_VID")) {
        return 0x303A;
    }
    if (equal_case(name, "$_CURRENT_PID")) {
        return 0x4010;
    }
    if (equal_case(name, "$_RANDOM_INT")) {
        int64_t minimum = runtime->random_min;
        int64_t maximum = runtime->random_max;
        if (maximum < minimum) {
            int64_t swap = minimum;
            minimum = maximum;
            maximum = swap;
        }
        uint64_t range = (uint64_t)(maximum - minimum) + 1;
        return minimum + (int64_t)(random_u32(runtime) % range);
    }
    *found = false;
    return 0;
}

static int64_t expression_parse_primary(expression_parser_t *parser)
{
    expression_skip_space(parser);
    if (expression_match(parser, "(")) {
        int64_t value = expression_parse_or(parser);
        if (!expression_match(parser, ")")) {
            parser->ok = false;
        }
        return value;
    }

    size_t start = parser->position;
    if (start < parser->input.length &&
        isdigit((unsigned char)parser->input.data[start])) {
        int base = 10;
        if (start + 2 <= parser->input.length && parser->input.data[start] == '0' &&
            (parser->input.data[start + 1] == 'x' || parser->input.data[start + 1] == 'X')) {
            base = 16;
            parser->position += 2;
        }
        uint64_t value = 0;
        size_t digits = 0;
        while (parser->position < parser->input.length) {
            unsigned char character = (unsigned char)parser->input.data[parser->position];
            int digit = isdigit(character) ? character - '0'
                      : (base == 16 && character >= 'a' && character <= 'f') ? character - 'a' + 10
                      : (base == 16 && character >= 'A' && character <= 'F') ? character - 'A' + 10
                      : -1;
            if (digit < 0 || digit >= base) {
                break;
            }
            value = value * (unsigned)base + (unsigned)digit;
            ++parser->position;
            ++digits;
        }
        if (digits == 0 || value > INT64_MAX) {
            parser->ok = false;
        }
        return (int64_t)value;
    }

    if (start < parser->input.length &&
        (isalpha((unsigned char)parser->input.data[start]) ||
         parser->input.data[start] == '_' || parser->input.data[start] == '$' ||
         parser->input.data[start] == '#')) {
        ++parser->position;
        while (parser->position < parser->input.length &&
               (isalnum((unsigned char)parser->input.data[parser->position]) ||
                parser->input.data[parser->position] == '_')) {
            ++parser->position;
        }
        slice_t name = {
            parser->input.data + start,
            parser->position - start,
        };
        if (equal_case(name, "TRUE")) {
            return 1;
        }
        if (equal_case(name, "FALSE")) {
            return 0;
        }
        expression_skip_space(parser);
        if (parser->position < parser->input.length && parser->input.data[parser->position] == '(') {
            ++parser->position;
            expression_skip_space(parser);
            if (parser->position >= parser->input.length || parser->input.data[parser->position] != ')') {
                parser->ok = false;
                return 0;
            }
            ++parser->position;
            function_t *function = find_function(parser->runtime, name);
            int64_t value = 0;
            if (function == NULL || !run_function(parser->runtime, function, &value)) {
                parser->ok = false;
            }
            return value;
        }

        bool found = false;
        int64_t internal = expression_internal_variable(parser->runtime, name, &found);
        if (found) {
            return internal;
        }
        int constant = constant_index(parser->runtime, name);
        if (constant >= 0) {
            expression_parser_t nested = {
                .runtime = parser->runtime,
                .input = parser->runtime->constants[constant].replacement,
                .source_line = parser->source_line,
                .ok = true,
            };
            int64_t value = expression_parse_or(&nested);
            expression_skip_space(&nested);
            if (!nested.ok || nested.position != nested.input.length) {
                parser->ok = false;
            }
            return value;
        }
        int index = variable_index(parser->runtime, name);
        if (index < 0) {
            parser->ok = false;
            return 0;
        }
        return parser->runtime->variables[index].value;
    }

    parser->ok = false;
    return 0;
}

static int64_t expression_parse_unary(expression_parser_t *parser)
{
    if (expression_match(parser, "!")) {
        return !expression_parse_unary(parser);
    }
    if (expression_match_keyword(parser, "NOT")) {
        return !expression_parse_unary(parser);
    }
    if (expression_match(parser, "-")) {
        return -expression_parse_unary(parser);
    }
    if (expression_match(parser, "+")) {
        return expression_parse_unary(parser);
    }
    if (expression_match(parser, "~")) {
        return ~expression_parse_unary(parser);
    }
    return expression_parse_primary(parser);
}

static int64_t expression_parse_power(expression_parser_t *parser)
{
    int64_t base = expression_parse_unary(parser);
    if (!parser->ok || !expression_match(parser, "^")) {
        return base;
    }
    int64_t exponent = expression_parse_power(parser);
    if (exponent < 0 || exponent > 63) {
        parser->ok = false;
        return 0;
    }
    int64_t result = 1;
    for (int64_t i = 0; i < exponent; ++i) {
        int64_t next;
        if (__builtin_mul_overflow(result, base, &next)) {
            parser->ok = false;
            return 0;
        }
        result = next;
    }
    return result;
}

static int64_t expression_parse_multiply(expression_parser_t *parser)
{
    int64_t value = expression_parse_power(parser);
    while (parser->ok) {
        if (expression_match(parser, "*")) {
            value *= expression_parse_power(parser);
        } else if (expression_match(parser, "/")) {
            int64_t divisor = expression_parse_power(parser);
            if (divisor == 0) {
                parser->ok = false;
            } else {
                value /= divisor;
            }
        } else if (expression_match(parser, "%")) {
            int64_t divisor = expression_parse_power(parser);
            if (divisor == 0) {
                parser->ok = false;
            } else {
                value %= divisor;
            }
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_add(expression_parser_t *parser)
{
    int64_t value = expression_parse_multiply(parser);
    while (parser->ok) {
        if (expression_match(parser, "+")) {
            value += expression_parse_multiply(parser);
        } else if (expression_match(parser, "-")) {
            value -= expression_parse_multiply(parser);
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_shift(expression_parser_t *parser)
{
    int64_t value = expression_parse_add(parser);
    while (parser->ok) {
        if (expression_match(parser, "<<")) {
            int64_t count = expression_parse_add(parser);
            if (count < 0 || count >= 64) {
                parser->ok = false;
            } else {
                value <<= count;
            }
        } else if (expression_match(parser, ">>")) {
            int64_t count = expression_parse_add(parser);
            if (count < 0 || count >= 64) {
                parser->ok = false;
            } else {
                value >>= count;
            }
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_compare(expression_parser_t *parser)
{
    int64_t value = expression_parse_shift(parser);
    while (parser->ok) {
        if (expression_match(parser, "<=")) {
            value = value <= expression_parse_shift(parser);
        } else if (expression_match(parser, ">=")) {
            value = value >= expression_parse_shift(parser);
        } else if (expression_match(parser, "<")) {
            value = value < expression_parse_shift(parser);
        } else if (expression_match(parser, ">")) {
            value = value > expression_parse_shift(parser);
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_equal(expression_parser_t *parser)
{
    int64_t value = expression_parse_compare(parser);
    while (parser->ok) {
        if (expression_match(parser, "==")) {
            value = value == expression_parse_compare(parser);
        } else if (expression_match(parser, "!=")) {
            value = value != expression_parse_compare(parser);
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_bit_and(expression_parser_t *parser)
{
    int64_t value = expression_parse_equal(parser);
    while (parser->ok) {
        expression_skip_space(parser);
        if (parser->position + 1 < parser->input.length &&
            parser->input.data[parser->position] == '&' &&
            parser->input.data[parser->position + 1] == '&') {
            break;
        }
        if (expression_match(parser, "&")) {
            value &= expression_parse_equal(parser);
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_bit_or(expression_parser_t *parser)
{
    int64_t value = expression_parse_bit_and(parser);
    while (parser->ok) {
        expression_skip_space(parser);
        if (parser->position + 1 < parser->input.length &&
            parser->input.data[parser->position] == '|' &&
            parser->input.data[parser->position + 1] == '|') {
            break;
        }
        if (expression_match(parser, "|")) {
            value |= expression_parse_bit_and(parser);
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_and(expression_parser_t *parser)
{
    int64_t value = expression_parse_bit_or(parser);
    while (parser->ok) {
        if (expression_match(parser, "&&") || expression_match_keyword(parser, "AND")) {
            int64_t right = expression_parse_bit_or(parser);
            value = value && right;
        } else {
            break;
        }
    }
    return value;
}

static int64_t expression_parse_or(expression_parser_t *parser)
{
    int64_t value = expression_parse_and(parser);
    while (parser->ok) {
        if (expression_match(parser, "||") || expression_match_keyword(parser, "OR")) {
            int64_t right = expression_parse_and(parser);
            value = value || right;
        } else {
            break;
        }
    }
    return value;
}

static bool evaluate_expression(runtime_t *runtime, slice_t expression, size_t line, int64_t *value)
{
    expression_parser_t parser = {
        .runtime = runtime,
        .input = trim(expression),
        .source_line = line,
        .ok = true,
    };
    *value = expression_parse_or(&parser);
    expression_skip_space(&parser);
    if (!parser.ok || parser.position != parser.input.length) {
        if (runtime->result.status == DUCKY_OK) {
            set_error(runtime, DUCKY_PARSE_ERROR, line, "Invalid expression");
        }
        return false;
    }
    return true;
}

static bool key_in_array(const uint8_t keys[6], uint8_t key)
{
    for (size_t i = 0; i < 6; ++i) {
        if (keys[i] == key) {
            return true;
        }
    }
    return false;
}

static bool add_key(uint8_t keys[6], uint8_t key)
{
    if (key == 0 || key_in_array(keys, key)) {
        return true;
    }
    for (size_t i = 0; i < 6; ++i) {
        if (keys[i] == 0) {
            keys[i] = key;
            return true;
        }
    }
    return false;
}

static void remove_key(uint8_t keys[6], uint8_t key)
{
    for (size_t i = 0; i < 6; ++i) {
        if (keys[i] == key) {
            keys[i] = 0;
        }
    }
}

static bool send_keyboard(runtime_t *runtime, uint8_t modifiers, const uint8_t keys[6], size_t line)
{
    if (runtime->io->keyboard == NULL ||
        !runtime->io->keyboard(runtime->io->context, modifiers, keys)) {
        set_error(runtime, DUCKY_IO_ERROR, line, "Keyboard report failed");
        return false;
    }
    return true;
}

static bool tap_keys(
    runtime_t *runtime,
    uint8_t modifiers,
    const uint8_t keys_to_tap[6],
    size_t line)
{
    uint8_t pressed[6];
    memcpy(pressed, runtime->held_keys, sizeof(pressed));
    for (size_t i = 0; i < 6; ++i) {
        if (!add_key(pressed, keys_to_tap[i])) {
            set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Keyboard rollover exceeds six keys");
            return false;
        }
    }
    if (!send_keyboard(runtime, runtime->held_modifiers | modifiers, pressed, line)) {
        return false;
    }
    delay_ms(runtime, runtime->config.key_press_ms);
    return send_keyboard(runtime, runtime->held_modifiers, runtime->held_keys, line);
}

static bool type_text_internal(runtime_t *runtime, slice_t text, size_t line, unsigned depth)
{
    if (depth > 8) {
        set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Constant expansion depth exceeded");
        return false;
    }
    char variable_text[32];
    if (text.length > 0 && (text.data[0] == '$' || text.data[0] == '#') &&
        variable_index(runtime, text) >= 0) {
        int index = variable_index(runtime, text);
        int length = snprintf(variable_text, sizeof(variable_text), "%" PRId64, runtime->variables[index].value);
        text = (slice_t){variable_text, length > 0 ? (size_t)length : 0};
    }

    for (size_t i = 0; i < text.length; ++i) {
        if (text.data[i] == '#') {
            size_t end = i + 1;
            while (end < text.length &&
                   (isalnum((unsigned char)text.data[end]) || text.data[end] == '_')) {
                ++end;
            }
            slice_t name = {text.data + i, end - i};
            int constant = constant_index(runtime, name);
            if (constant >= 0) {
                if (!type_text_internal(runtime, runtime->constants[constant].replacement, line, depth + 1)) {
                    return false;
                }
                i = end - 1;
                continue;
            }
        }
        uint8_t key = 0;
        uint8_t modifiers = 0;
        if (!ducky_ascii_to_key(text.data[i], &key, &modifiers)) {
            set_error(runtime, DUCKY_UNSUPPORTED, line, "STRING contains a character outside the US ASCII keymap");
            return false;
        }
        uint8_t keys[6] = {key};
        if (!tap_keys(runtime, modifiers, keys, line)) {
            return false;
        }
        if (runtime->jitter_enabled && runtime->jitter_max > 0) {
            delay_ms(runtime, random_u32(runtime) % ((uint32_t)runtime->jitter_max + 1));
        }
    }
    return true;
}

static bool type_text(runtime_t *runtime, slice_t text, size_t line)
{
    return type_text_internal(runtime, text, line, 0);
}

static bool next_token(slice_t *input, slice_t *token)
{
    *input = trim(*input);
    if (input->length == 0) {
        *token = (slice_t){0};
        return false;
    }
    size_t length = 0;
    while (length < input->length && !isspace((unsigned char)input->data[length]) &&
           input->data[length] != ',') {
        ++length;
    }
    *token = (slice_t){input->data, length};
    size_t consumed = length;
    while (consumed < input->length &&
           (isspace((unsigned char)input->data[consumed]) || input->data[consumed] == ',')) {
        ++consumed;
    }
    input->data += consumed;
    input->length -= consumed;
    return true;
}

static bool send_key_expression(runtime_t *runtime, slice_t expression, size_t line)
{
    uint8_t modifiers = 0;
    uint8_t keys[6] = {0};
    ducky_key_token_t special = {0};
    size_t special_count = 0;
    slice_t token;
    while (next_token(&expression, &token)) {
        ducky_key_token_t key = ducky_lookup_key(token.data, token.length);
        if (key.kind == DUCKY_KEY_TOKEN_INVALID) {
            set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Unknown key: ", token);
            return false;
        }
        if (key.kind == DUCKY_KEY_TOKEN_MODIFIER) {
            modifiers |= (uint8_t)key.value;
        } else if (key.kind == DUCKY_KEY_TOKEN_KEY) {
            modifiers |= key.implied_modifiers;
            if (!add_key(keys, (uint8_t)key.value)) {
                set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Keyboard rollover exceeds six keys");
                return false;
            }
        } else {
            special = key;
            ++special_count;
        }
    }
    if (special_count > 0) {
        if (special_count != 1 || modifiers != 0 || keys[0] != 0) {
            set_error(runtime, DUCKY_PARSE_ERROR, line, "Consumer and system controls must be sent alone");
            return false;
        }
        if (special.kind == DUCKY_KEY_TOKEN_CONSUMER) {
            if (runtime->io->consumer == NULL ||
                !runtime->io->consumer(runtime->io->context, special.value)) {
                set_error(runtime, DUCKY_IO_ERROR, line, "Consumer-control report failed");
                return false;
            }
            delay_ms(runtime, runtime->config.key_press_ms);
            if (!runtime->io->consumer(runtime->io->context, 0)) {
                set_error(runtime, DUCKY_IO_ERROR, line, "Consumer-control release failed");
                return false;
            }
            return true;
        }
        if (runtime->io->system == NULL ||
            !runtime->io->system(runtime->io->context, (uint8_t)special.value)) {
            set_error(runtime, DUCKY_IO_ERROR, line, "System-control report failed");
            return false;
        }
        delay_ms(runtime, runtime->config.key_press_ms);
        if (!runtime->io->system(runtime->io->context, 0)) {
            set_error(runtime, DUCKY_IO_ERROR, line, "System-control release failed");
            return false;
        }
        return true;
    }
    if (modifiers == 0 && keys[0] == 0) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "Empty key command");
        return false;
    }
    return tap_keys(runtime, modifiers, keys, line);
}

static bool update_held_keys(runtime_t *runtime, slice_t expression, bool hold, size_t line)
{
    if (expression.length == 0 && !hold) {
        runtime->held_modifiers = 0;
        memset(runtime->held_keys, 0, sizeof(runtime->held_keys));
        runtime->mouse_buttons = 0;
        if (!send_keyboard(runtime, 0, runtime->held_keys, line)) {
            return false;
        }
        return runtime->io->mouse == NULL ||
               runtime->io->mouse(runtime->io->context, 0, 0, 0, 0, 0);
    }
    slice_t token;
    while (next_token(&expression, &token)) {
        ducky_key_token_t key = ducky_lookup_key(token.data, token.length);
        if (key.kind == DUCKY_KEY_TOKEN_MODIFIER) {
            if (hold) {
                runtime->held_modifiers |= (uint8_t)key.value;
            } else {
                runtime->held_modifiers &= (uint8_t)~key.value;
            }
        } else if (key.kind == DUCKY_KEY_TOKEN_KEY) {
            if (hold) {
                if (!add_key(runtime->held_keys, (uint8_t)key.value)) {
                    set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Keyboard rollover exceeds six keys");
                    return false;
                }
                runtime->held_modifiers |= key.implied_modifiers;
            } else {
                remove_key(runtime->held_keys, (uint8_t)key.value);
                runtime->held_modifiers &= (uint8_t)~key.implied_modifiers;
            }
        } else {
            set_error(runtime, DUCKY_UNSUPPORTED, line, "HOLD supports keyboard keys and modifiers only");
            return false;
        }
    }
    return send_keyboard(runtime, runtime->held_modifiers, runtime->held_keys, line);
}

static bool parse_arguments(
    runtime_t *runtime,
    slice_t arguments,
    size_t line,
    int64_t *values,
    size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        slice_t token;
        if (!next_token(&arguments, &token) || !evaluate_expression(runtime, token, line, &values[i])) {
            if (runtime->result.status == DUCKY_OK) {
                set_error(runtime, DUCKY_PARSE_ERROR, line, "Missing or invalid command argument");
            }
            return false;
        }
    }
    if (trim(arguments).length != 0) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "Too many command arguments");
        return false;
    }
    return true;
}

static int8_t clamp_i8(int64_t value)
{
    return value < -127 ? -127 : value > 127 ? 127 : (int8_t)value;
}

static int16_t clamp_absolute(int64_t value)
{
    return value < 0 ? 0 : value > 32767 ? 32767 : (int16_t)value;
}

static bool send_mouse(runtime_t *runtime, int8_t x, int8_t y, int8_t wheel, int8_t pan, size_t line)
{
    if (runtime->io->mouse == NULL ||
        !runtime->io->mouse(runtime->io->context, runtime->mouse_buttons, x, y, wheel, pan)) {
        set_error(runtime, DUCKY_IO_ERROR, line, "Mouse report failed");
        return false;
    }
    return true;
}

static bool mouse_button_command(
    runtime_t *runtime,
    slice_t arguments,
    bool hold,
    bool release,
    size_t line)
{
    slice_t button_name;
    if (!next_token(&arguments, &button_name) || trim(arguments).length != 0) {
        set_error(runtime, DUCKY_PARSE_ERROR, line, "Mouse command requires one button name");
        return false;
    }
    uint8_t button;
    if (!ducky_lookup_mouse_button(button_name.data, button_name.length, &button)) {
        set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Unknown mouse button: ", button_name);
        return false;
    }
    if (hold) {
        runtime->mouse_buttons |= button;
        return send_mouse(runtime, 0, 0, 0, 0, line);
    }
    if (release) {
        runtime->mouse_buttons &= (uint8_t)~button;
        return send_mouse(runtime, 0, 0, 0, 0, line);
    }
    uint8_t previous = runtime->mouse_buttons;
    runtime->mouse_buttons |= button;
    if (!send_mouse(runtime, 0, 0, 0, 0, line)) {
        return false;
    }
    delay_ms(runtime, runtime->config.key_press_ms);
    runtime->mouse_buttons = previous;
    return send_mouse(runtime, 0, 0, 0, 0, line);
}

static bool wait_for_lock(runtime_t *runtime, uint8_t mask, bool desired, size_t line)
{
    if (runtime->io->keyboard_leds == NULL) {
        set_error(runtime, DUCKY_UNSUPPORTED, line, "Host keyboard LED feedback is unavailable");
        return false;
    }
    uint32_t elapsed = 0;
    while (((runtime->io->keyboard_leds(runtime->io->context) & mask) != 0) != desired) {
        if (runtime->config.lock_wait_timeout_ms != 0 &&
            elapsed >= runtime->config.lock_wait_timeout_ms) {
            set_error(runtime, DUCKY_IO_ERROR, line, "Timed out waiting for host lock state");
            return false;
        }
        delay_ms(runtime, 5);
        elapsed += 5;
    }
    return true;
}

static bool wait_for_lock_change(runtime_t *runtime, uint8_t mask, size_t line)
{
    if (runtime->io->keyboard_leds == NULL) {
        set_error(runtime, DUCKY_UNSUPPORTED, line, "Host keyboard LED feedback is unavailable");
        return false;
    }
    bool initial = (runtime->io->keyboard_leds(runtime->io->context) & mask) != 0;
    uint32_t elapsed = 0;
    while (((runtime->io->keyboard_leds(runtime->io->context) & mask) != 0) == initial) {
        if (runtime->config.lock_wait_timeout_ms != 0 &&
            elapsed >= runtime->config.lock_wait_timeout_ms) {
            set_error(runtime, DUCKY_IO_ERROR, line, "Timed out waiting for host lock state change");
            return false;
        }
        delay_ms(runtime, 5);
        elapsed += 5;
    }
    return true;
}

static bool execute_button_block(runtime_t *runtime)
{
    if (runtime->button_first_line == SIZE_MAX) {
        return true;
    }
    int64_t ignored = 0;
    run_outcome_t outcome = run_range(
        runtime,
        runtime->button_first_line + 1,
        runtime->button_end_line,
        false,
        &ignored);
    return outcome == RUN_FINISHED;
}

static bool execute_action(runtime_t *runtime, size_t line_number, bool *recognized)
{
    slice_t line = get_line(runtime, line_number);
    slice_t arguments;
    slice_t command = first_word(line, &arguments);
    *recognized = true;

    if (equal_case(command, "ATTACKMODE")) {
        bool hid = false;
        slice_t token;
        while (next_token(&arguments, &token)) {
            if (equal_case(token, "HID")) {
                hid = true;
            } else {
                set_error_word(runtime, DUCKY_UNSUPPORTED, line_number, "Unsupported ATTACKMODE option: ", token);
                return false;
            }
        }
        if (!hid) {
            set_error(runtime, DUCKY_UNSUPPORTED, line_number, "Only ATTACKMODE HID is supported during execution");
            return false;
        }
        return true;
    }
    if (equal_case(command, "DELAY")) {
        int64_t value;
        if (!evaluate_expression(runtime, arguments, line_number, &value) || value < 0 || value > UINT32_MAX) {
            if (runtime->result.status == DUCKY_OK) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "DELAY must be between 0 and UINT32_MAX");
            }
            return false;
        }
        delay_ms(runtime, (uint32_t)value);
        return true;
    }
    if (equal_case(command, "DEFAULT_DELAY") || equal_case(command, "DEFAULTDELAY")) {
        int64_t value;
        if (!evaluate_expression(runtime, arguments, line_number, &value) || value < 0 || value > UINT32_MAX) {
            if (runtime->result.status == DUCKY_OK) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "DEFAULT_DELAY is out of range");
            }
            return false;
        }
        runtime->default_delay_ms = (uint32_t)value;
        return true;
    }
    if (equal_case(command, "STRING") || equal_case(command, "STRINGLN")) {
        if (!type_text(runtime, arguments, line_number)) {
            return false;
        }
        if (equal_case(command, "STRINGLN")) {
            uint8_t enter[6] = {0x28};
            return tap_keys(runtime, 0, enter, line_number);
        }
        return true;
    }
    if (equal_case(command, "HOLD")) {
        return update_held_keys(runtime, arguments, true, line_number);
    }
    if (equal_case(command, "RELEASE")) {
        return update_held_keys(runtime, arguments, false, line_number);
    }
    if (equal_case(command, "INJECT_MOD")) {
        return arguments.length == 0 || send_key_expression(runtime, arguments, line_number);
    }
    if (equal_case(command, "RESET")) {
        return update_held_keys(runtime, (slice_t){0}, false, line_number);
    }
    if (equal_case(command, "MOUSE_MOVE")) {
        int64_t values[2];
        return parse_arguments(runtime, arguments, line_number, values, 2) &&
               send_mouse(runtime, clamp_i8(values[0]), clamp_i8(values[1]), 0, 0, line_number);
    }
    if (equal_case(command, "MOUSE_WHEEL")) {
        int64_t value;
        return parse_arguments(runtime, arguments, line_number, &value, 1) &&
               send_mouse(runtime, 0, 0, clamp_i8(value), 0, line_number);
    }
    if (equal_case(command, "MOUSE_PAN")) {
        int64_t value;
        return parse_arguments(runtime, arguments, line_number, &value, 1) &&
               send_mouse(runtime, 0, 0, 0, clamp_i8(value), line_number);
    }
    if (equal_case(command, "MOUSE_CLICK")) {
        return mouse_button_command(runtime, arguments, false, false, line_number);
    }
    if (equal_case(command, "MOUSE_HOLD")) {
        return mouse_button_command(runtime, arguments, true, false, line_number);
    }
    if (equal_case(command, "MOUSE_RELEASE")) {
        return mouse_button_command(runtime, arguments, false, true, line_number);
    }
    if (equal_case(command, "MOUSE_ABSOLUTE")) {
        int64_t values[2];
        if (!parse_arguments(runtime, arguments, line_number, values, 2)) {
            return false;
        }
        if (runtime->io->absolute_mouse == NULL ||
            !runtime->io->absolute_mouse(
                runtime->io->context,
                runtime->mouse_buttons,
                clamp_absolute(values[0]),
                clamp_absolute(values[1]),
                0,
                0)) {
            set_error(runtime, DUCKY_IO_ERROR, line_number, "Absolute-mouse report failed");
            return false;
        }
        return true;
    }
    if (equal_case(command, "WAIT_FOR_BUTTON_PRESS")) {
        if (!runtime->button_enabled || runtime->io->wait_for_button == NULL) {
            set_error(runtime, DUCKY_UNSUPPORTED, line_number, "Payload button is disabled or unavailable");
            return false;
        }
        runtime->button_push_received = runtime->io->wait_for_button(
            runtime->io->context,
            runtime->config.button_timeout_ms);
        return !runtime->button_push_received || execute_button_block(runtime);
    }
    if (equal_case(command, "ENABLE_BUTTON")) {
        runtime->button_enabled = true;
        return true;
    }
    if (equal_case(command, "DISABLE_BUTTON")) {
        runtime->button_enabled = false;
        return true;
    }
    if (equal_case(command, "LED_ON") || equal_case(command, "LED_R") ||
        equal_case(command, "LED_G") || equal_case(command, "LED_OFF")) {
        if (runtime->io->status_led != NULL) {
            runtime->io->status_led(runtime->io->context, !equal_case(command, "LED_OFF"));
        }
        return true;
    }
    if (equal_case(command, "WAIT_FOR_CAPS_ON")) {
        return wait_for_lock(runtime, DUCKY_LED_CAPS_LOCK, true, line_number);
    }
    if (equal_case(command, "WAIT_FOR_CAPS_OFF")) {
        return wait_for_lock(runtime, DUCKY_LED_CAPS_LOCK, false, line_number);
    }
    if (equal_case(command, "WAIT_FOR_CAPS_CHANGE")) {
        return wait_for_lock_change(runtime, DUCKY_LED_CAPS_LOCK, line_number);
    }
    if (equal_case(command, "WAIT_FOR_NUM_ON")) {
        return wait_for_lock(runtime, DUCKY_LED_NUM_LOCK, true, line_number);
    }
    if (equal_case(command, "WAIT_FOR_NUM_OFF")) {
        return wait_for_lock(runtime, DUCKY_LED_NUM_LOCK, false, line_number);
    }
    if (equal_case(command, "WAIT_FOR_NUM_CHANGE")) {
        return wait_for_lock_change(runtime, DUCKY_LED_NUM_LOCK, line_number);
    }
    if (equal_case(command, "WAIT_FOR_SCROLL_ON")) {
        return wait_for_lock(runtime, DUCKY_LED_SCROLL_LOCK, true, line_number);
    }
    if (equal_case(command, "WAIT_FOR_SCROLL_OFF")) {
        return wait_for_lock(runtime, DUCKY_LED_SCROLL_LOCK, false, line_number);
    }
    if (equal_case(command, "WAIT_FOR_SCROLL_CHANGE")) {
        return wait_for_lock_change(runtime, DUCKY_LED_SCROLL_LOCK, line_number);
    }
    if (equal_case(command, "SAVE_HOST_KEYBOARD_LOCK_STATE")) {
        runtime->saved_lock_state = runtime->io->keyboard_leds != NULL
            ? runtime->io->keyboard_leds(runtime->io->context)
            : 0;
        runtime->lock_state_saved = true;
        return true;
    }
    if (equal_case(command, "RESTORE_HOST_KEYBOARD_LOCK_STATE")) {
        if (!runtime->lock_state_saved || runtime->io->keyboard_leds == NULL) {
            set_error(runtime, DUCKY_UNSUPPORTED, line_number, "No saved keyboard lock state");
            return false;
        }
        const uint8_t masks[] = {DUCKY_LED_CAPS_LOCK, DUCKY_LED_NUM_LOCK, DUCKY_LED_SCROLL_LOCK};
        const uint8_t keys[] = {0x39, 0x53, 0x47};
        for (size_t i = 0; i < 3; ++i) {
            uint8_t current = runtime->io->keyboard_leds(runtime->io->context);
            if ((current & masks[i]) != (runtime->saved_lock_state & masks[i])) {
                uint8_t keycodes[6] = {keys[i]};
                if (!tap_keys(runtime, 0, keycodes, line_number)) {
                    return false;
                }
                if (!wait_for_lock(runtime, masks[i], (runtime->saved_lock_state & masks[i]) != 0, line_number)) {
                    return false;
                }
            }
        }
        return true;
    }
    if (equal_case(command, "RANDOM_LOWERCASE_LETTER") ||
        equal_case(command, "RANDOM_UPPERCASE_LETTER") ||
        equal_case(command, "RANDOM_LETTER") ||
        equal_case(command, "RANDOM_NUMBER")) {
        char character;
        uint32_t value = random_u32(runtime);
        if (equal_case(command, "RANDOM_LOWERCASE_LETTER")) {
            character = (char)('a' + value % 26);
        } else if (equal_case(command, "RANDOM_UPPERCASE_LETTER")) {
            character = (char)('A' + value % 26);
        } else if (equal_case(command, "RANDOM_LETTER")) {
            character = value & 1 ? (char)('a' + value % 26) : (char)('A' + value % 26);
        } else {
            character = (char)('0' + value % 10);
        }
        return type_text(runtime, (slice_t){&character, 1}, line_number);
    }

    *recognized = false;
    return send_key_expression(runtime, line, line_number);
}

static bool parse_assignment(
    runtime_t *runtime,
    slice_t line,
    size_t source_line,
    bool define,
    bool read_only)
{
    line = trim(line);
    size_t name_length = 0;
    while (name_length < line.length &&
           (isalnum((unsigned char)line.data[name_length]) || line.data[name_length] == '_' ||
            line.data[name_length] == '$' || line.data[name_length] == '#')) {
        ++name_length;
    }
    slice_t name = {line.data, name_length};
    char prefix = read_only ? '#' : '$';
    if (!valid_name(name, prefix)) {
        set_error(runtime, DUCKY_PARSE_ERROR, source_line, "Invalid variable or constant name");
        return false;
    }
    slice_t rest = trim((slice_t){line.data + name_length, line.length - name_length});
    if (rest.length == 0 || rest.data[0] != '=') {
        set_error(runtime, DUCKY_PARSE_ERROR, source_line, "Assignment requires '='");
        return false;
    }
    rest = trim((slice_t){rest.data + 1, rest.length - 1});
    int64_t value;
    if (!evaluate_expression(runtime, rest, source_line, &value)) {
        return false;
    }
    if (name.length >= 2 && name.data[0] == '$' && name.data[1] == '_') {
        if (define) {
            set_error(runtime, DUCKY_PARSE_ERROR, source_line, "Internal variables are assigned without VAR");
            return false;
        }
        return set_internal_variable(runtime, name, value, source_line);
    }
    return set_variable(runtime, name, value, define, read_only, source_line);
}

static bool is_command_at(runtime_t *runtime, size_t line_number, const char *command)
{
    slice_t arguments;
    return equal_case(first_word(get_line(runtime, line_number), &arguments), command);
}

static size_t find_matching_forward(
    runtime_t *runtime,
    size_t opener_line,
    size_t end_line,
    const char *opener,
    const char *closer)
{
    unsigned depth = 0;
    for (size_t line = opener_line + 1; line < end_line; ++line) {
        if (is_command_at(runtime, line, opener)) {
            ++depth;
        } else if (is_command_at(runtime, line, closer)) {
            if (depth == 0) {
                return line;
            }
            --depth;
        }
    }
    return SIZE_MAX;
}

static size_t find_matching_backward(
    runtime_t *runtime,
    size_t closer_line,
    size_t first_line,
    const char *opener,
    const char *closer)
{
    unsigned depth = 0;
    size_t line = closer_line;
    while (line > first_line) {
        --line;
        if (is_command_at(runtime, line, closer)) {
            ++depth;
        } else if (is_command_at(runtime, line, opener)) {
            if (depth == 0) {
                return line;
            }
            --depth;
        }
    }
    return SIZE_MAX;
}

static slice_t conditional_expression(slice_t arguments)
{
    arguments = trim(arguments);
    if (arguments.length >= 4 &&
        equal_case((slice_t){arguments.data + arguments.length - 4, 4}, "THEN")) {
        arguments.length -= 4;
        arguments = trim(arguments);
    }
    return arguments;
}

static size_t select_false_if_branch(runtime_t *runtime, size_t if_line, size_t end_line)
{
    unsigned depth = 0;
    for (size_t line = if_line + 1; line < end_line; ++line) {
        slice_t arguments;
        slice_t command = first_word(get_line(runtime, line), &arguments);
        if (equal_case(command, "IF")) {
            ++depth;
        } else if (equal_case(command, "END_IF")) {
            if (depth == 0) {
                return line + 1;
            }
            --depth;
        } else if (depth == 0 && equal_case(command, "ELSE")) {
            slice_t second_arguments;
            slice_t second = first_word(arguments, &second_arguments);
            if (equal_case(second, "IF")) {
                int64_t condition;
                if (!evaluate_expression(
                        runtime,
                        conditional_expression(second_arguments),
                        line,
                        &condition)) {
                    return SIZE_MAX;
                }
                if (condition) {
                    return line + 1;
                }
            } else if (arguments.length == 0) {
                return line + 1;
            }
        }
    }
    set_error(runtime, DUCKY_PARSE_ERROR, if_line, "IF without matching END_IF");
    return SIZE_MAX;
}

static bool parse_function_declaration(slice_t arguments, slice_t *name)
{
    arguments = trim(arguments);
    if (arguments.length < 3 || arguments.data[arguments.length - 2] != '(' ||
        arguments.data[arguments.length - 1] != ')') {
        return false;
    }
    arguments.length -= 2;
    arguments = trim(arguments);
    if (arguments.length == 0 || arguments.length > DUCKY_MAX_NAME ||
        !(isalpha((unsigned char)arguments.data[0]) || arguments.data[0] == '_')) {
        return false;
    }
    for (size_t i = 1; i < arguments.length; ++i) {
        if (!(isalnum((unsigned char)arguments.data[i]) || arguments.data[i] == '_')) {
            return false;
        }
    }
    *name = arguments;
    return true;
}

static bool scan_blocks(runtime_t *runtime)
{
    runtime->button_first_line = SIZE_MAX;
    runtime->button_end_line = SIZE_MAX;
    for (size_t line = 0; line < runtime->line_count; ++line) {
        slice_t arguments;
        slice_t command = first_word(get_line(runtime, line), &arguments);
        if (equal_case(command, "FUNCTION")) {
            slice_t name;
            if (!parse_function_declaration(arguments, &name)) {
                set_error(runtime, DUCKY_PARSE_ERROR, line, "Invalid FUNCTION declaration");
                return false;
            }
            size_t end = find_matching_forward(
                runtime, line, runtime->line_count, "FUNCTION", "END_FUNCTION");
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line, "FUNCTION without END_FUNCTION");
                return false;
            }
            if (runtime->function_count == DUCKY_MAX_FUNCTIONS) {
                set_error(runtime, DUCKY_LIMIT_EXCEEDED, line, "Too many functions");
                return false;
            }
            if (find_function(runtime, name) != NULL) {
                set_error_word(runtime, DUCKY_PARSE_ERROR, line, "Duplicate function: ", name);
                return false;
            }
            function_t *function = &runtime->functions[runtime->function_count++];
            memcpy(function->name, name.data, name.length);
            function->name[name.length] = '\0';
            function->first_line = line;
            function->end_line = end;
            line = end;
        } else if (equal_case(command, "BUTTON_DEF")) {
            if (runtime->button_first_line != SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line, "Only one BUTTON_DEF block is allowed");
                return false;
            }
            size_t end = find_matching_forward(
                runtime, line, runtime->line_count, "BUTTON_DEF", "END_BUTTON");
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line, "BUTTON_DEF without END_BUTTON");
                return false;
            }
            runtime->button_first_line = line;
            runtime->button_end_line = end;
            line = end;
        }
    }
    return true;
}

static size_t skip_else_branch(runtime_t *runtime, size_t line_number, size_t end_line)
{
    unsigned depth = 0;
    for (size_t line = line_number + 1; line < end_line; ++line) {
        if (is_command_at(runtime, line, "IF")) {
            ++depth;
        } else if (is_command_at(runtime, line, "END_IF")) {
            if (depth == 0) {
                return line + 1;
            }
            --depth;
        }
    }
    return SIZE_MAX;
}

static size_t find_simple_terminator(
    runtime_t *runtime,
    size_t first_line,
    size_t end_line,
    const char *terminator)
{
    for (size_t line = first_line + 1; line < end_line; ++line) {
        if (is_command_at(runtime, line, terminator)) {
            return line;
        }
    }
    return SIZE_MAX;
}

static run_outcome_t run_range(
    runtime_t *runtime,
    size_t first_line,
    size_t end_line,
    bool is_function,
    int64_t *return_value)
{
    size_t previous_action = SIZE_MAX;
    size_t line_number = first_line;
    while (line_number < end_line) {
        if (++runtime->execution_steps > runtime->config.max_execution_steps) {
            set_error(runtime, DUCKY_LIMIT_EXCEEDED, line_number, "Maximum execution step count exceeded");
            return RUN_FAILED;
        }

        slice_t line = get_line(runtime, line_number);
        slice_t arguments;
        slice_t command = first_word(line, &arguments);
        if (command.length == 0 || equal_case(command, "REM")) {
            ++line_number;
            continue;
        }
        if (equal_case(command, "REM_BLOCK")) {
            size_t end = find_matching_forward(runtime, line_number, end_line, "REM_BLOCK", "END_REM");
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "REM_BLOCK without END_REM");
                return RUN_FAILED;
            }
            line_number = end + 1;
            continue;
        }
        if (equal_case(command, "FUNCTION")) {
            size_t end = find_matching_forward(runtime, line_number, end_line, "FUNCTION", "END_FUNCTION");
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "FUNCTION without END_FUNCTION");
                return RUN_FAILED;
            }
            line_number = end + 1;
            continue;
        }
        if (equal_case(command, "BUTTON_DEF")) {
            size_t end = find_matching_forward(runtime, line_number, end_line, "BUTTON_DEF", "END_BUTTON");
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "BUTTON_DEF without END_BUTTON");
                return RUN_FAILED;
            }
            line_number = end + 1;
            continue;
        }
        if ((equal_case(command, "STRING") || equal_case(command, "STRINGLN")) &&
            arguments.length == 0) {
            const bool newline = equal_case(command, "STRINGLN");
            const char *terminator = newline ? "END_STRINGLN" : "END_STRING";
            size_t end = find_simple_terminator(runtime, line_number, end_line, terminator);
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "STRING block has no matching terminator");
                return RUN_FAILED;
            }
            for (size_t content_line = line_number + 1; content_line < end; ++content_line) {
                if (!type_text(runtime, get_line(runtime, content_line), content_line)) {
                    return RUN_FAILED;
                }
                if (newline) {
                    uint8_t enter[6] = {0x28};
                    if (!tap_keys(runtime, 0, enter, content_line)) {
                        return RUN_FAILED;
                    }
                }
                delay_ms(runtime, runtime->default_delay_ms);
            }
            previous_action = SIZE_MAX;
            line_number = end + 1;
            continue;
        }
        if (equal_case(command, "VAR") || equal_case(command, "LET")) {
            if (!parse_assignment(runtime, arguments, line_number, true, false)) {
                return RUN_FAILED;
            }
            ++line_number;
            continue;
        }
        if (equal_case(command, "DEFINE")) {
            if (!define_constant(runtime, arguments, line_number)) {
                return RUN_FAILED;
            }
            ++line_number;
            continue;
        }
        if (line.data[0] == '$') {
            if (!parse_assignment(runtime, line, line_number, false, false)) {
                return RUN_FAILED;
            }
            ++line_number;
            continue;
        }
        if (equal_case(command, "IF")) {
            int64_t condition;
            if (!evaluate_expression(
                    runtime,
                    conditional_expression(arguments),
                    line_number,
                    &condition)) {
                return RUN_FAILED;
            }
            if (condition) {
                ++line_number;
            } else {
                line_number = select_false_if_branch(runtime, line_number, end_line);
                if (line_number == SIZE_MAX) {
                    return RUN_FAILED;
                }
            }
            continue;
        }
        if (equal_case(command, "ELSE")) {
            size_t end = skip_else_branch(runtime, line_number, end_line);
            if (end == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "ELSE without END_IF");
                return RUN_FAILED;
            }
            line_number = end;
            continue;
        }
        if (equal_case(command, "END_IF")) {
            ++line_number;
            continue;
        }
        if (equal_case(command, "WHILE")) {
            int64_t condition;
            if (!evaluate_expression(runtime, arguments, line_number, &condition)) {
                return RUN_FAILED;
            }
            if (condition) {
                ++line_number;
            } else {
                size_t end = find_matching_forward(runtime, line_number, end_line, "WHILE", "END_WHILE");
                if (end == SIZE_MAX) {
                    set_error(runtime, DUCKY_PARSE_ERROR, line_number, "WHILE without END_WHILE");
                    return RUN_FAILED;
                }
                line_number = end + 1;
            }
            continue;
        }
        if (equal_case(command, "END_WHILE")) {
            size_t start = find_matching_backward(runtime, line_number, first_line, "WHILE", "END_WHILE");
            if (start == SIZE_MAX) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "END_WHILE without WHILE");
                return RUN_FAILED;
            }
            line_number = start;
            continue;
        }
        if (equal_case(command, "RETURN")) {
            if (!is_function) {
                set_error(runtime, DUCKY_PARSE_ERROR, line_number, "RETURN used outside a function");
                return RUN_FAILED;
            }
            *return_value = 0;
            if (arguments.length > 0 &&
                !evaluate_expression(runtime, arguments, line_number, return_value)) {
                return RUN_FAILED;
            }
            return RUN_RETURNED;
        }
        if (equal_case(command, "STOP_PAYLOAD")) {
            return RUN_STOPPED;
        }
        if (equal_case(command, "RESTART_PAYLOAD")) {
            if (is_function || first_line != 0) {
                set_error(runtime, DUCKY_UNSUPPORTED, line_number, "RESTART_PAYLOAD cannot be used in a nested block");
                return RUN_FAILED;
            }
            line_number = 0;
            previous_action = SIZE_MAX;
            continue;
        }
        if (equal_case(command, "REPEAT")) {
            int64_t repeat_count;
            if (previous_action == SIZE_MAX ||
                !evaluate_expression(runtime, arguments, line_number, &repeat_count) ||
                repeat_count < 0 || repeat_count > UINT32_MAX) {
                if (runtime->result.status == DUCKY_OK) {
                    set_error(runtime, DUCKY_PARSE_ERROR, line_number, "Invalid REPEAT count or no previous action");
                }
                return RUN_FAILED;
            }
            for (int64_t i = 0; i < repeat_count; ++i) {
                bool recognized = false;
                if (!execute_action(runtime, previous_action, &recognized)) {
                    return RUN_FAILED;
                }
                delay_ms(runtime, runtime->default_delay_ms);
            }
            ++line_number;
            continue;
        }

        if (arguments.length == 0 && command.length >= 3 &&
            command.data[command.length - 2] == '(' && command.data[command.length - 1] == ')') {
            slice_t name = {command.data, command.length - 2};
            function_t *function = find_function(runtime, name);
            int64_t ignored;
            if (function == NULL) {
                set_error_word(runtime, DUCKY_PARSE_ERROR, line_number, "Unknown function: ", name);
                return RUN_FAILED;
            }
            if (!run_function(runtime, function, &ignored)) {
                return RUN_FAILED;
            }
            delay_ms(runtime, runtime->default_delay_ms);
            previous_action = SIZE_MAX;
            ++line_number;
            continue;
        }

        bool recognized = false;
        if (!execute_action(runtime, line_number, &recognized)) {
            return RUN_FAILED;
        }
        delay_ms(runtime, runtime->default_delay_ms);
        previous_action = line_number;
        ++line_number;
    }
    return RUN_FINISHED;
}

static bool build_line_index(runtime_t *runtime)
{
    size_t count = runtime->script_length == 0 ? 0 : 1;
    for (size_t i = 0; i < runtime->script_length; ++i) {
        if (runtime->script[i] == '\n' && i + 1 < runtime->script_length) {
            ++count;
        }
    }
    if (count > runtime->config.max_lines) {
        set_error(runtime, DUCKY_LIMIT_EXCEEDED, 0, "Script has too many lines");
        return false;
    }
    runtime->line_offsets = malloc((count + 1) * sizeof(runtime->line_offsets[0]));
    if (runtime->line_offsets == NULL) {
        set_error(runtime, DUCKY_OUT_OF_MEMORY, 0, "Could not allocate line index");
        return false;
    }
    runtime->line_count = count;
    if (count == 0) {
        runtime->line_offsets[0] = 0;
        return true;
    }
    size_t line = 0;
    runtime->line_offsets[line++] = 0;
    for (size_t i = 0; i < runtime->script_length && line < count; ++i) {
        if (runtime->script[i] == '\n' && i + 1 < runtime->script_length) {
            runtime->line_offsets[line++] = i + 1;
        }
    }
    runtime->line_offsets[count] = runtime->script_length;
    return true;
}

ducky_result_t ducky_run(
    const char *script,
    size_t script_length,
    const ducky_io_t *io,
    const ducky_config_t *config)
{
    ducky_result_t invalid = {
        .status = DUCKY_INVALID_ARGUMENT,
        .line = 0,
        .message = "Invalid DuckyScript runtime argument",
    };
    if ((script == NULL && script_length != 0) || io == NULL || io->keyboard == NULL ||
        io->delay_ms == NULL) {
        return invalid;
    }

    runtime_t *runtime = calloc(1, sizeof(*runtime));
    if (runtime == NULL) {
        invalid.status = DUCKY_OUT_OF_MEMORY;
        snprintf(invalid.message, sizeof(invalid.message), "Could not allocate DuckyScript runtime");
        return invalid;
    }
    *runtime = (runtime_t){
        .script = script != NULL ? script : "",
        .script_length = script_length,
        .io = io,
        .config = config != NULL ? *config : DUCKY_CONFIG_DEFAULT(),
        .result = {.status = DUCKY_OK},
        .button_enabled = true,
        .fallback_random = 0x6D2B79F5U,
        .random_max = UINT16_MAX,
        .jitter_max = 20,
        .button_debounce_ms = 1000,
        .system_leds_enabled = true,
    };
    if (runtime->config.max_lines == 0 || runtime->config.max_execution_steps == 0) {
        free(runtime);
        return invalid;
    }
    if (!build_line_index(runtime) || !scan_blocks(runtime)) {
        ducky_result_t result = runtime->result;
        free(runtime->line_offsets);
        free(runtime);
        return result;
    }

    int64_t ignored = 0;
    run_outcome_t outcome = run_range(runtime, 0, runtime->line_count, false, &ignored);
    if (outcome == RUN_STOPPED && runtime->result.status == DUCKY_OK) {
        runtime->result.status = DUCKY_STOPPED;
        snprintf(runtime->result.message, sizeof(runtime->result.message), "Payload stopped by STOP_PAYLOAD");
    } else if (outcome == RUN_FAILED && runtime->result.status == DUCKY_OK) {
        runtime->result.status = DUCKY_PARSE_ERROR;
        snprintf(runtime->result.message, sizeof(runtime->result.message), "Payload execution failed");
    }

    /* A final neutral report prevents a failed script from leaving host input stuck. */
    memset(runtime->held_keys, 0, sizeof(runtime->held_keys));
    runtime->held_modifiers = 0;
    runtime->mouse_buttons = 0;
    io->keyboard(io->context, 0, runtime->held_keys);
    if (io->mouse != NULL) {
        io->mouse(io->context, 0, 0, 0, 0, 0);
    }
    ducky_result_t result = runtime->result;
    free(runtime->line_offsets);
    free(runtime);
    return result;
}

const char *ducky_status_name(ducky_status_t status)
{
    switch (status) {
    case DUCKY_OK: return "ok";
    case DUCKY_INVALID_ARGUMENT: return "invalid argument";
    case DUCKY_OUT_OF_MEMORY: return "out of memory";
    case DUCKY_PARSE_ERROR: return "parse error";
    case DUCKY_UNSUPPORTED: return "unsupported";
    case DUCKY_IO_ERROR: return "I/O error";
    case DUCKY_LIMIT_EXCEEDED: return "limit exceeded";
    case DUCKY_STOPPED: return "stopped";
    default: return "unknown";
    }
}
