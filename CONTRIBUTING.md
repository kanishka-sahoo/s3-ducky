# Contributing

Bug fixes, tests, documentation, and DuckyScript compatibility work are all
welcome. For a larger change, open an issue first so we can agree on the shape
of it before either of us spends much time on code.

Please keep payloads harmless and reproducible. Do not submit credentials,
private data, or examples aimed at systems you are not allowed to test. Report
security problems privately using [SECURITY.md](SECURITY.md).

## Set up and test

The firmware targets the Seeed Studio XIAO ESP32-S3 and ESP-IDF 5.5. The
[build instructions](README.md#build-from-source) use Espressif's Docker image
so everyone builds with the same toolchain.

The interpreter tests only need Make and a C11 compiler:

```sh
make -C tests/host clean test
```

Run the sanitizer build too if your compiler supports it:

```sh
make -C tests/host clean test \
  CFLAGS='-std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer'
```

Changes to USB, storage, GPIO, configuration, or mode switching also need a
clean ESP-IDF build and a test on the board. Test HID input only on a machine
you own or have explicit permission to use.

## Patch guidelines

- Keep a patch focused. Put unrelated cleanup in a separate change.
- Follow the existing C style and fix new compiler warnings.
- Add host tests for parser or interpreter behavior.
- Update the docs when commands, setup, hardware behavior, or compatibility
  changes.
- Do not commit `build/`, `managed_components/`, or `sdkconfig`. Commit
  `dependencies.lock` when you intentionally change a dependency.
- Keep the safe defaults: first boot opens the script drive, and running a
  payload requires a physical button press.

For a release, update `version.txt` using semantic versioning. The workflow
creates `v<version>` only once; it does not replace an existing tag or release
asset. Dependency updates should include matching changes to
`THIRD_PARTY_NOTICES.txt` and `dependencies.lock`.

In a pull request, explain the problem, why you chose this approach, how you
tested it, and which board and host OS you used. Contributions are accepted
under Apache-2.0, so only submit work you have the right to license.
