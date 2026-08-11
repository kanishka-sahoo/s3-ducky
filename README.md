# s3-ducky

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![Firmware release](https://img.shields.io/github/v/release/kanishka-sahoo/s3-ducky?include_prereleases&label=firmware)](https://github.com/kanishka-sahoo/s3-ducky/releases)

s3-ducky turns a Seeed Studio XIAO ESP32-S3 into a small USB HID device with a
writable script drive. It can send keyboard, mouse, media, and system-control
reports from a `payload.txt` file.

A payload never runs just because the board was plugged in. You have to press
BOOT while the board is in HID mode. Only use it with computers you own or have
permission to test; the host treats its input like input from a real keyboard.

The firmware is still pre-release. Script support and the flash layout may
change between versions.

## How the two modes work

The board presents one USB device at a time:

| Mode | What the computer sees | BOOT button |
| --- | --- | --- |
| HID | Keyboard, mouse, media, and system controls | Short press runs `payload.txt`; hold for 2 seconds to switch modes |
| Upload | A FAT drive named `S3 DUCKY` | Hold for 2 seconds to switch modes |

The first boot opens the upload drive, not the HID interface. This gives you a
chance to inspect or replace the starter payload before the board can type
anything. The chosen mode is saved in NVS and survives a restart.

Only one side mounts the script partition at a time. The computer owns it in
upload mode; the firmware owns it in HID mode. Eject the drive before switching
back to HID so the computer has time to flush pending writes.

On the XIAO, native USB uses GPIO19 (D-) and GPIO20 (D+). The amber LED is on
GPIO21 and BOOT is GPIO0. Because GPIO0 is also a boot strap, mode changes happen
after the button is released.

## Install a release

Download `s3-ducky-v<version>.tar.gz` from the
[latest release](https://github.com/kanishka-sahoo/s3-ducky/releases/latest) and
extract it. The merged image, `s3-ducky-full.bin`, is written at address `0x0`.

Flashing replaces the bootloader, partition table, and application. Copy your
payload off the board first if you want to keep it.

Put the XIAO into its ROM bootloader:

1. Unplug it.
2. Hold BOOT and plug it back in.
3. Release BOOT when the ROM USB device appears.

### esptool

Install esptool 5.x, then run this from the extracted release directory. Replace
`PORT` with the serial port for your board (`/dev/cu.usbmodem...` on macOS,
`/dev/ttyACM0` on Linux, or a name such as `COM3` on Windows).

```sh
python -m pip install "esptool>=5,<6"
python -m esptool --chip esp32s3 \
  --port PORT --baud 460800 \
  --before default-reset --after hard-reset \
  write-flash 0x0 s3-ducky-full.bin
```

Try `--baud 115200` if the write is unreliable. Reconnect the board after the
flash if it does not restart on its own. A normal first boot should show the
`S3 DUCKY` drive.

The archive includes `SHA256SUMS`. On systems with `sha256sum`, check the files
with:

```sh
sha256sum -c SHA256SUMS
```

### Browser flasher

Espressif's [web flasher](https://espressif.github.io/esptool-js/) works in a
browser with Web Serial, such as Chrome or Edge.

1. Enter the ROM bootloader using the steps above.
2. Open the flasher, choose **Connect**, and select the XIAO.
3. Add `s3-ducky-full.bin` at address `0x0`.
4. Set the mode to `DIO`, frequency to `80 MHz`, and flash size to `8 MB`.
5. Choose **Program** and wait for it to finish before unplugging the board.

If the board is missing from the device list, close any serial monitor, repeat
the BOOT sequence, and check that the USB cable carries data.

## Build from source

The project builds with ESP-IDF 5.5.5. The Docker image keeps the toolchain
version fixed and downloads the `esp_tinyusb` managed component during setup.
The version embedded in the firmware and USB strings comes from `version.txt`.

```sh
docker run --rm \
  -e IDF_TARGET=esp32s3 \
  -v "$PWD:/project" \
  -w /project \
  espressif/idf:v5.5.5 \
  idf.py build
```

To flash the separate build outputs:

```sh
esptool --chip esp32s3 \
  --port /dev/cu.usbmodem1* --baud 460800 \
  --before default-reset --after hard-reset \
  write-flash \
  --flash-mode dio --flash-size 8MB --flash-freq 80m \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0x10000 build/s3_ducky.bin
```

Use your board's real port if that macOS pattern does not match. If esptool
cannot connect, enter the ROM bootloader manually. Logs go to UART0 because the
native USB peripheral belongs to TinyUSB while the application is running.

This layout assumes the XIAO ESP32-S3 model with 8 MiB of flash and 8 MiB of
octal PSRAM. The factory app gets 2 MiB and the FAT script partition gets about
5.94 MiB.

## Load a payload

1. Start the board in upload mode. From HID mode, hold BOOT for 2 seconds.
2. Edit `payload.txt` on the `S3 DUCKY` drive.
3. Save it and eject the drive.
4. Hold BOOT for 2 seconds. The board restarts in HID mode.
5. Focus a safe test window and press BOOT once.

The LED stays on while the script runs. One blink means it finished; five quick
blinks mean the interpreter stopped on an error. Upload mode starts with three
short blinks. UART0 logs include the source line for parser errors.

## DuckyScript support

The interpreter covers DuckyScript 1.0 and the parts of DuckyScript 3 used by
most straightforward HID payloads:

- text, delays, repeats, chords, held keys, and modifiers;
- keyboard keys through F24, keypad keys, media keys, and system controls;
- variables, constants, expressions, conditionals, loops, and functions;
- button handlers, lock-key state, random values, jitter, and LED commands;
- relative and absolute mouse movement, scrolling, and five mouse buttons.

[docs/DUCKYSCRIPT.md](docs/DUCKYSCRIPT.md) lists the accepted syntax. Text uses
a US keyboard map. Storage and exfiltration commands, mixed attack modes,
non-US layouts, and unlisted vendor internals are not implemented.

`payload.txt` may be at most 256 KiB and 8,192 lines. A 100,000-step limit stops
runaway loops. The interpreter releases held keys and mouse buttons whenever it
exits, including after an error.

## Tests

The interpreter is portable C, so its tests do not need ESP-IDF or a board:

```sh
make -C tests/host clean test
make -C tests/host clean test \
  CFLAGS='-std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer'
```

Run `idf.py build` as well when a change touches the firmware integration. CI
uses ESP-IDF 5.5.5 and `esp_tinyusb` 2.2.1.

Pushes to `main` build a firmware archive with the binaries, flash notes,
checksums, license notices, and an SPDX bill of materials. If the matching
`v<version>` tag does not exist, the workflow publishes a GitHub release.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) before sending a patch. Security reports
belong in the private channel described in [SECURITY.md](SECURITY.md), not in a
public issue.

The code is licensed under [Apache-2.0](LICENSE). Dependency licenses are listed
in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Development builds use Espressif VID `0x303A` with PIDs `0x4010` and `0x4011`.
Those identifiers are not suitable for a product; use a VID/PID allocation you
own before distributing hardware.

## References

- [ESP-IDF USB device API for ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/usb_device.html)
- [Espressif `esp_tinyusb`](https://components.espressif.com/components/espressif/esp_tinyusb)
- [Seeed Studio XIAO ESP32-S3 guide](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/)
- [Hak5 DuckyScript quick reference](https://docs.hak5.org/hak5-usb-rubber-ducky/duckyscript-tm-quick-reference)
