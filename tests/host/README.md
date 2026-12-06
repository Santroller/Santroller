# Host tests

Unit tests for firmware logic, built natively with GoogleTest. Nothing here needs a Pico.

```sh
cmake -S tests/host -B build-tests -G Ninja
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

An installed GoogleTest is used when there is one, otherwise it is downloaded. Tests build with ASan and
UBSan by default; pass `-DSANTROLLER_TESTS_SANITIZE=OFF` to turn them off. The submodules needed are
`lib/tinyusb` (HID / MIDI definitions), `lib/btstack`, `lib/uzlib` (the radio tests' crc32) and `lib/pico_pio_usb`
(the hub tests), the same ones `.github/workflows/host-tests.yml` checks out.

## Layout

- `unit/` – tests for code with no hardware dependencies, all in the `santroller_tests` executable
  (listed in `CMakeLists.txt`).
- `cmake/<area>.cmake` – an area that needs real firmware sources compiled against fakes gets its own
  executable here. Every file in `cmake/` is included automatically; reuse `santroller_headers`,
  `santroller_proto` and `santroller_hidparser` from the main `CMakeLists.txt`.
- `support/` – shared test helpers, plus fakes for SDK / TinyUSB / BTstack functions. Fakes for an area go
  in `support/<area>/` so areas don't step on each other.

The Xbox One legacy adapter omits `Windows.Xbox.Input.Gamepad` by default (keeping `MadCatz.Xbox.Module.Brangus`,
`Activision.Xbox.Input.GH7`, and `Windows.Xbox.Input.NavigationController`) so five-fret/pro guitars and drums
announce device info and report the WLA layout immediately without waiting for Rock Band 4's query, while gamepads
and `LiveGuitar` still send `NavigationController` buttons (`0x20` bytes 0–1 with bytes 2–13 zeroed) and Guide
virtual-key events outside of Rock Band 4. GH7 output (`0x22`) selects guitar reports (`0x21`) for `LiveGuitar`
profiles alongside navigation (`0x20`); QUIESCE stops guitar reports while keeping navigation, and Rock Band 4
device-info requests exclude non-instruments completely. GIP device tests cover these transitions and unchanged-input
resends. Guitar reports are polled even without input changes; navigation reports are change-only.
Only five-fret/pro guitars and drums occupy RB4 legacy slots or send legacy device-info/input reports;
gamepads, six-fret guitars and other unsupported profiles are excluded before the four-player limit.
Enabling WLA gamepad support (`xboxOneLegacyAdapterGamepadSupport`) adds `Windows.Xbox.Input.Gamepad` to the
descriptor so gamepads get working triggers and sticks outside of Rock Band 4 (with six-fret navigation matching
PlasticBand's stock guitar layout: White 2/3 and GHTV excluded, strum as signed left-stick Y). Older configs'
retired field 11 option is ignored.
When Xbox One mode is forced by a profile, it uses the native identity of the first reporting profile,
even with WLA enabled or several players attached. This lets Fortnite Festival on PC see a standard guitar.
Forced mode overrides sticky WLA identity; idle WLA retention remains unforced-only.
With WLA enabled, an existing Xbox One adapter is also reused when no profiles match, without adding a
config interface or re-enumerating. This preserves console authentication while the authentication
gamepad is unplugged and a guitar is connected. Config-loader and GIP tests cover the idle gap,
keep-alives, and subsequent GHL input without another authentication.

## Writing tests

Profile action and input-trigger tests cover **Reload Profiles**: a hold longer than the configurator's
default 1000 ms clears latched startup selections and opens the startup window before profiles load.
Only currently held startup triggers match; normal reloads still preserve their selections.
Held actions require release when loaded with their button down, preventing a reload loop.

Input-decoder tests use real nanopb messages to cover shortcuts nested in cycling, toggle, held
and shifted inputs, including independent forward/reverse children in either wire order.
Each nested field owns its decoded result, preventing lost modifiers, self-ownership and reload
crashes. Missing devices remain inert, and failed decodes release their partially built trees.

Firmware-upload state tests in `inputs/firmware_update_test.cpp` cover deferred config reloads,
mode changes and device-stack restarts, and the upload inactivity timeout (including clock wrap).
During configurator-driven firmware uploads, normal device/profile processing and config flash
commits are paused, while USB host/device transport and Bluetooth requests remain serviced.
Unrelated writes are refused. Upload errors or 10 seconds without firmware packets release the
busy state; queued reloads and restarts are then processed normally.
The configurator also ignores reload notifications and pauses background config/profile reads
and config saves during the upload, without suppressing debug output or peripheral update events.

Prefer testing pure logic. When firmware logic is tangled with hardware or USB / Bluetooth stacks, move
the logic into a header-only class or function under `include/protocols/` (like `hid_keyboard.hpp` and
`ble_midi.hpp`) and keep the device class as a thin wrapper around it. Only fall back to compiling a
firmware `.cpp` against fakes when extracting the logic isn't practical.

Expected values come from the protocol, spec or the device's real behaviour, never from just running the
code and copying what it printed.
