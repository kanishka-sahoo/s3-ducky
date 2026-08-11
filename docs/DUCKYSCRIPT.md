# DuckyScript support

Commands are case-insensitive; variable and function names are not. Both LF and
CRLF line endings work. `STRING` uses a US keyboard map and accepts printable
US-ASCII, plus tabs and newlines where the command allows them.

## Commands

| Kind | Accepted syntax |
| --- | --- |
| Comments | `REM ...`, or `REM_BLOCK` through `END_REM` |
| Text | `STRING text`, `STRINGLN text`, or a block ending with `END_STRING` / `END_STRINGLN` |
| Timing | `DELAY expression`, `DEFAULT_DELAY expression`, `DEFAULTDELAY expression` |
| Repeat | `REPEAT expression` runs the previous action again |
| Chords | Space-separated keys and modifiers, such as `CTRL SHIFT ESCAPE` |
| Held input | `HOLD keys`, `RELEASE keys`; bare `RELEASE` and `RESET` release all keyboard and mouse state |
| Attack mode | `ATTACKMODE HID` is accepted but does nothing because HID is already active |
| Branches and loops | `IF expression [THEN]`, `ELSE IF expression [THEN]`, `ELSE`, `END_IF`, `WHILE expression`, `END_WHILE` |
| Variables | `VAR $name = expression`, `LET $name = expression`, then `$name = expression` |
| Constants | `DEFINE #NAME replacement`; constants expand in text and expressions |
| Functions | `FUNCTION name()` through `END_FUNCTION`, called with `name()`; `RETURN [expression]` |
| Exit and restart | `STOP_PAYLOAD`, `RESTART_PAYLOAD` |

Expressions accept decimal and hexadecimal integers, `TRUE`, `FALSE`,
parentheses, unary `!`, `NOT`, `-`, `+`, and `~`, plus these binary operators:
`^`, `*`, `/`, `%`, `+`, `-`, `<<`, `>>`, comparisons, equality, bitwise
`&`/`|`, and logical `&&`/`AND`/`||`/`OR`.

## Keys and controls

Letters, digits, and printable one-character keys can be used directly. Named
keys include:

- `CTRL`, `SHIFT`, `ALT`, and `GUI`, including left/right forms and the common
  aliases `CONTROL`, `OPTION`, `ALTGR`, `WINDOWS`, `COMMAND`, and `META`;
- `ENTER`, `ESCAPE`, `BACKSPACE`, `TAB`, `SPACE`, lock keys, navigation and
  arrow keys, `PRINTSCREEN`, `PAUSE`, application/menu, keyboard power, F1-F24,
  keypad digits, and keypad operators;
- `MEDIA_PLAY_PAUSE`, `MEDIA_NEXT`, `MEDIA_PREVIOUS`, `MEDIA_STOP`,
  `MEDIA_EJECT`, mute, volume, and brightness controls;
- `SYSTEM_POWER`, `SYSTEM_SLEEP`, and `SYSTEM_WAKE`.

Consumer and system controls must be the only key on their line. Keyboard
chords are limited to six non-modifier keys, matching a standard boot keyboard.

`INJECT_MOD keys` sends a chord with the modifiers that are already held. A
bare `INJECT_MOD` is also accepted.

## Mouse commands

These commands are s3-ducky extensions, not Hak5 DuckyScript commands.

| Command | Result |
| --- | --- |
| `MOUSE_MOVE x y` | Relative movement; each axis is clamped to -127..127 |
| `MOUSE_WHEEL amount` | Vertical scrolling, clamped to -127..127 |
| `MOUSE_PAN amount` | Horizontal scrolling, clamped to -127..127 |
| `MOUSE_CLICK button` | Press and release a button |
| `MOUSE_HOLD button` | Keep a button held for later reports |
| `MOUSE_RELEASE button` | Release a held button |
| `MOUSE_ABSOLUTE x y` | Absolute position; each axis is clamped to 0..32767 |

Buttons are `LEFT`, `RIGHT`, `MIDDLE`, `BACK`/`BACKWARD`, and `FORWARD`.

## Button, LED, and host state

One button handler can be declared between `BUTTON_DEF` and `END_BUTTON`. It
runs when `WAIT_FOR_BUTTON_PRESS` sees a BOOT press. The handler is synchronous:
the current script waits for it to finish. `ENABLE_BUTTON` and `DISABLE_BUTTON`
turn the handler on and off.

The lock-state commands read the host's keyboard LED report:

- `WAIT_FOR_CAPS_ON`, `WAIT_FOR_CAPS_OFF`, `WAIT_FOR_CAPS_CHANGE`;
- `WAIT_FOR_NUM_ON`, `WAIT_FOR_NUM_OFF`, `WAIT_FOR_NUM_CHANGE`;
- `WAIT_FOR_SCROLL_ON`, `WAIT_FOR_SCROLL_OFF`, `WAIT_FOR_SCROLL_CHANGE`;
- `SAVE_HOST_KEYBOARD_LOCK_STATE` and `RESTORE_HOST_KEYBOARD_LOCK_STATE`.

Lock waits time out after 60 seconds. `LED_ON`, `LED_OFF`, `LED_R`, and `LED_G`
all control the XIAO's single amber LED, so the color names make no visible
difference on this board.

Random character commands are `RANDOM_LOWERCASE_LETTER`,
`RANDOM_UPPERCASE_LETTER`, `RANDOM_LETTER`, and `RANDOM_NUMBER`.

The interpreter exposes these read-only values:

```text
$_CAPSLOCK_ON  $_NUMLOCK_ON  $_SCROLLLOCK_ON
$_BUTTON_ENABLED  $_BUTTON_PUSH_RECEIVED  $_BUTTON_USER_DEFINED
$_BUTTON_TIMEOUT  $_RANDOM_MIN  $_RANDOM_MAX  $_RANDOM_INT
$_JITTER_ENABLED  $_JITTER_MAX  $_SYSTEM_LEDS_ENABLED
$_CURRENT_VID  $_CURRENT_PID
```

The button enabled/push/timeout values, random min/max, jitter enabled/max, and
system LEDs enabled values may be assigned. Their range is 0..65535.

## What is not supported

This interpreter is not a drop-in implementation of every DuckyScript 3
feature. It does not support mixed `ATTACKMODE` configurations, storage or
exfiltration commands, attack-mode save/restore, arbitrary VID/PID strings,
non-US layout packs, or vendor internals not listed above.

Unknown or unsupported syntax stops the script with a line-numbered error. Held
keys and mouse buttons are released before control returns.
