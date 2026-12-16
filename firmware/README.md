# Firmware and device commands

This is the working ESP-IDF firmware extracted from Hey Taby for public
development. Start at [INSTALL.md](../INSTALL.md) to install a prebuilt release.

## Build from source

Install **ESP-IDF v5.4.2** using
[Espressif's setup guide](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/get-started/index.html).
Use the installer on Windows or Espressif's install/export scripts on macOS/Linux.
Open the configured ESP-IDF terminal. Its Python/toolchain environment is
separate from the small `.venv` used for prebuilt installation.

From the repository root:

```sh
python tools/check.py
python -m unittest discover -s tests -v
python tools/build.py amoled-1.64
python tools/build.py round-1.32
```

Each board gets its own `firmware/build-BOARD` and `firmware/sdkconfig.BOARD`.
No Node, app repository, private service, factory registry, or editing software
is required. The asset packs are already present; ESP-IDF makes their SPIFFS images.
Dependencies are pinned in `main/idf_component.yml` and `dependencies.lock`.
The SDK fetches managed components during configuration; they are not vendored.

After a successful build, make a complete install bundle:

```sh
python tools/package_release.py amoled-1.64
python tools/package_release.py round-1.32
```

This writes `dist/taby-BOARD.zip`, its checksum, and an extracted bundle directory.
Packaging refuses to overwrite an existing bundle directory; choose a fresh
`--output` directory for another run. Use [INSTALL.md](../INSTALL.md) to inspect,
flash, and verify it. Source builds are development builds until tested and
released; do not call them an official downloaded release.

The GitHub build workflow builds both boards and attaches installation bundles
to successful runs. Maintainers publish tested bundles together in a GitHub
Release, with release notes stating the exact boards/revisions tested. CI never
publishes automatically and never connects to a physical device.

## Talk to Taby

USB uses newline-terminated UTF-8 commands at 115200 baud. Open only the chosen
port, keep DTR/RTS deasserted for normal control, and close it afterward. Do not
run another client while the Taby app owns the device. Responses can arrive in
chunks alongside logs: assemble complete lines and match the expected `TABY:`
prefix, with a bounded timeout. `tools/device.py` shows a working Python example.

| Send (followed by newline) | Response / behavior |
| --- | --- |
| `PING` | `TABY:PONG` |
| `INFO` | `TABY:INFO { ... }`, including `hardware_target`, `firmware_version`, `assets_version` |
| `confirmation` | Play that animation; `TABY:OK <STATE>` on acceptance |
| `dizzy_loop` (an ID this board has no clip for) | Nothing changes; `TABY:OK <STATE> unsupported_animation dizzy_loop` |
| `UI/title_subtitle?demo:HELLO\|FROM MY PROJECT` | Show a text card |
| `UI/choice_2?demo:TAKE A BREAK?\|YES\|LATER` | Show a two-choice prompt |
| `CHOICE_SIGNAL` | `TABY:CHOICE_SIGNAL {"signal":N,"selection":"..."}` |
| `UI/timer?demo:FOCUS\|60\|60\|\|run\|0` | Show a running timer |
| `CLEAR` | Clear the active presentation; `TABY:OK <STATE>` |
| `EYE_MOTION calm` (or `normal`, `still`) | Set how much the resting face's eyes move; `TABY:EYE_MOTION {"mode":"calm",...}` |
| `EYE_MOTION?` | `TABY:EYE_MOTION {"mode":"normal","modes":["normal","calm","still"]}` |

The backslashes before table pipes are Markdown escaping only; commands contain
literal `|` separators, never `\|`. For example:

```text
UI/title_subtitle?demo:HELLO|FROM MY PROJECT
```

Animation IDs are listed in `assets/BOARD/manifest.json`. Round and rectangle
packs differ; inspect the selected pack before choosing an ID. `TABY:OK` means
the protocol accepted the command, not that a person verified the image.
An animation ID (`a-z`, `0-9`, `_`, up to 80 characters, alone or as
`intro>loop`) that this board has no clip for is ignored: the face keeps what it
was showing and the reply is `TABY:OK <STATE> unsupported_animation <ID>`, so a
client that treats `TABY:ERR` as a lost device stays connected. Since 1.1.1,
`INFO` lists `unsupported_animation` and `clear` in `capabilities`. Other
unsupported commands return `TABY:ERR ...`. Keep control strings in English;
display text can differ, subject to the fonts' supported glyphs. Avoid protocol
delimiters/newlines in user-provided text and keep labels short.

### Building

Since 1.3.0, with the 1.64 pack 0.4.0, the rectangular board has
`building_loop`: Taby lays bricks, a working look the desktop picks for a
question that makes or changes something. `fishing_short`, which nothing
played, left that pack to make room for it.

### The live face

Since 1.3.0 the 1.64 board draws talking live: the desktop notch's own Rive
character, wearing the mouth motion the app sends as `VOICE_MOTION` lines, and
`INFO` lists `voice_motion` in `capabilities`. Since 1.4.0 resting
(`idle_01_loop`, and the idle state) and listening (`listening_loop`) are
live too, and so is working (`working_loop`): the wizard's hat and wand, with
the stars the wand throws, so the face goes from listening to working to
talking by the character's own transitions, as the notch's does. On the board
working starts straight in the wand swing: the file's way in
(`prossesingFirst`, a second of the wand held still by the hat) is skipped by
pointing its one transition at the swing (`prossesingtwo`), blended over
300 ms. The stars
are the character file's one Rive script, which the board has no engine for;
the firmware draws them with a port of that script (`taby_stars`). Every
other animation is still its GIF, the magnifier and the bricks among them.
Before one
plays, the face rests on its neutral face for about half a second, which is
where the pack's clips start; after one, the face starts there again. The
character is placed where the pack draws Taby's resting face. An intro sent
before a live loop (`listening_in>listening_loop`, `working_in>working_loop`)
is skipped, since the face
makes its own way in. A dark screen draws nothing. The round board keeps its
GIFs.

Talking with no `VOICE_MOTION` (from an app that sends none) talks by itself: after half a second without the
app's first run, the mouth moves through made-up syllables, as unsynced with
the voice as the talking clip it replaces. Before this the face talked with its
mouth shut where 1.2.0's clip had moved it. A run that comes, even a late one,
takes over, and from then on a pause in the app's motion is a shut mouth.

The 1.64 pack 0.4.1 redraws `taby_response_ready_in` with its loop's 24
colours; the first one had 8, so its tongue and glow showed wrong until the
loop took over.

### Calmer eyes

Since 1.2.0, `INFO` lists `eye_motion` in `capabilities` and reports the
current `eye_motion`. The setting changes only the resting face (`idle_01_loop`,
what the idle state shows); every other animation plays as drawn.

- `normal` plays the resting face as drawn: frequent blinks, a small tilt, and a
  long look to each side, every nine seconds.
- `calm` holds the eyes centred for 3 to 7 seconds between blinks and adds the
  small tilt every 20 to 60 seconds. It never plays the long looks.
- `still` keeps the eyes centred, with one gentle blink every 4 to 9 seconds.

On the 1.64 board since 1.4.0 the resting face is the live character:
`normal` is its own idle loop (blinks, a tilt, looks to each side), `calm`
holds its neutral face with a blink every 3 to 7 seconds and the idle loop's
tilt after every five to eight blinks, and `still` holds it with a blink
every 4 to 9 seconds. Between blinks nothing is drawn.

The device keeps the choice across restarts, and `FACTORY_RESET` returns it to
`normal`. An unknown mode is `TABY:ERR eye_motion_invalid_value` and changes
nothing; older firmware answers `TABY:ERR unsupported_command`. The setting is
USB only. `python tools/device.py eye-motion --port PORT [--mode calm]` reads
or sets it. The firmware plays the resting face's own frames in a different
order, so nothing new is added to the asset packs. The frames it uses are
listed in `main/taby_eye_motion.h` and checked by `tests/test_eye_motion.py`.

Read the initial choice signal before displaying a new prompt, then handle a
changed signal once. The wire protocol has no application-level session or
prompt identifier in its choice result: the controlling client owns correlation,
supersession, timeouts, and deduplication. Device input is not blanket approval
to perform unrelated actions in a host application.

`INFO` in this inherited firmware also contains network/setup fields. The public
helper prints only an allowlisted version/hardware summary; do not publish raw
INFO/DIAG output, Wi-Fi credentials, or personal device logs in issues.

### The Christmas rest

On the 1.64 board the app can dress Taby's resting face for Christmas:
`SEASON christmas hat <seconds>` (Taby in a Santa hat, small coloured lights
down both sides of the screen) or `SEASON christmas lights <seconds>` (the
lights alone, for a Taby that wears a printed hat); the seconds, 1 to 43,200,
are still required and end nothing since 1.4.3. `SEASON off` ends it;
`SEASON?` answers
`TABY:SEASON {"season":"christmas","look":"hat","seconds_left":43200,"max_seconds":43200}`
(`seconds_left` is 0 when off and the most otherwise).

While it lasts, the live resting face wears the dress: the app's hat and
lights as pictures (`main/christmas_dress.bin`, made by
`tools/christmas_dress.py`), put on the panel before the face each frame, so
the face moves exactly as it does without them, the hat goes where the face
goes, and the face is drawn over the dress, so the eyes are never covered.
The Eyes setting still decides how the face moves (still stays still), and
a dark screen draws nothing. Every other face takes the dress off at once.
While the live face is not there (it loads for a few seconds after a start),
the rest plays the clip `christmas_idle_hat_loop` or
`christmas_idle_lights_loop` from the pack instead.

Since 1.4.3 the look is kept across power, as the Eyes setting is: the last
look an app tells (hat, lights or off) is stored and holds until it tells
another, and a unit never told rests in the hat. The device has no clock, so
nothing ends a look by itself; the app ends the season (the desktop app tells
`off` when it connects after 6 January). Telling the stored look again
writes nothing. USB only, like `EYE_MOTION`.
`INFO` lists `season` in `capabilities` and reports the look as `season`;
`DIAG` reports how smoothly the live face draws (`live_fps`, `live_draw_ms`,
`live_draw_worst_ms`, over the last five seconds). The round board has no
Christmas clips and no `SEASON`. The logic is in `main/taby_season.c` and
`main/taby_dress.c`, tested by `tests/test_season.py` and
`tests/test_dress.py`.

### Touch that is silent at start

The 1.64 board has no reset line to its touch chip, so a chip reset (an
update, a USB reconnect) does not restart it, and afterwards the chip can stay
silent for seconds or minutes. Since 1.4.1 the board starts without touch when
the chip has not answered after eight tries 25 ms apart: the face, USB and
Bluetooth work, and taps and holds do nothing yet. A low-priority task tries
the chip again once a second and takes touch up when it answers, without a
restart. Before 1.4.1 a silent chip ended the whole start, and the board
restarted about every three seconds until it answered. The logic is in
`main/taby_touch_start.c`, tested by `tests/test_touch_start.py`. The round
board resets its touch chip through its own pin and still needs it to start.

### Bluetooth and local Wi-Fi

Select Bluetooth on the device to use its BLE GATT service:
`54414259-0000-4000-a000-000000000001`. Write a short UTF-8 animation or `UI/...`
command as one characteristic value (without the USB newline) to the
characteristic ending in `0002`; subscribe to events on `0003` before writing.
`0004` is readable state, and `0005` is readable power information. Since 1.4.4
`0006` is the latest choice the face was pressed for, readable and notified to a
subscriber: `{"signal":3,"choice":"left"}` (`left`, `right` or `none`, counted as
USB's `CHOICE_SIGNAL` counts). `0007` says who the Taby is, with exactly three
keys: `{"protocol":2,"deviceId":"taby_…","firmwareVersion":"1.4.4"}`, the id
being USB INFO's `device_id`. USB INFO lists `bluetooth_v2` in `capabilities`
for this, and the desktop app offers Bluetooth only to a Taby that lists it.
Also since 1.4.4 Bluetooth does what USB does. `0008` says what the Taby can
do, with USB INFO's key names: `schema`, `device_id`, `firmware_version`,
`assets_version`, `hardware_target`, `display_shape` and `capabilities` (INFO's
list without the USB-serial-only `info`, `diag`, `logs` and `wifi_setup`), at
most 480 bytes, one long read. `0009` is the face's latest gesture as
`GESTURE_SIGNAL` says it, readable and notified to a subscriber. The command
path takes `BRIGHTNESS`, `EYE_MOTION`, `SEASON`, `VOICE_MOTION`,
`GESTURE_SIGNAL`, `CHOICE_SIGNAL`, `PING` and `TRANSPORT_DEFAULT usb`, and
answers each with USB's reply without `TABY:` and with `OK ` in front where USB
has no OK or ERR word: `OK SEASON {"season":"christmas","look":"hat",…}`.
`INFO`, `DIAG`, `LOGS`, Wi-Fi setup, `CLAIM` and the resets stay USB-only
(`ERR unsupported_command <WORD>`). `TRANSPORT_DEFAULT usb`, over either link,
turns Bluetooth off at once: USB saved as the default, the link ended, the radio
shut down, no restart and no card. INFO and `0008` list `bluetooth_off` for this. The Taby advertises the name `Taby ` and the
last six characters of its `device_id` (INFO's `bluetooth_name`), so an app that
has just turned Bluetooth on over USB knows which one to connect. The payloads
are in `main/taby_ble_payload.c` and `main/taby_ble_commands.c`, tested by
`tests/test_bluetooth.py` and `tests/test_bluetooth_contract.py`. The firmware
supports one controller at a time and does not use BLE bonding. BLE event payloads
use their own `READY`/`OK`/`ERR` messages rather than USB's `TABY:` prefix; an
animation the board lacks is a successful write answered
`OK <STATE> unsupported_animation <ID>`.
For payload details and limits, see `main/taby_ble_transport.c`.

After explicitly setting up Wi-Fi on the device, local HTTP supports `GET /ping`,
`GET /state`, `GET /touch`, `GET /v1/reusable/choice-signal`, and
`GET /cmd?c=confirmation` on the device's local IP. URL-encode the command value
when using a `UI/...` command. These inherited local endpoints have no request
authentication; use them only on a trusted local network, never by exposing the
device to the Internet. See `main/taby_http_server.c` for the implementation.
USB remains the firmware-install route for both boards.

Custom integrations, including MCP servers, are maintained by their authors.
The supported first-party integration is in the Taby app.

## Add a board

1. Add a board entry to `boards.json`, with an explicit model/revision and flash size.
2. Add isolated defaults and partitions under `targets/BOARD/` and wire the target
   into `CMakeLists.txt`. Add hardware initialization through the board adapter;
   do not change existing boards' pins to accommodate a new one.
3. Add an `assets/BOARD/` pack suited to its resolution and flash capacity, and
   select it in `main/CMakeLists.txt`. Keep semantic animation IDs compatible.
4. Extend the build matrix in `.github/workflows/build.yml` and installation
   validation if the new chip/layout differs from the current ESP32-S3 contract.
5. Verify a fresh build, USB install/recovery, display, touch, and app commands on
   real hardware. Record results in the PR before adding it to supported displays.

Do not infer board support from screen size or the ESP32 chip alone. Waveshare's
1.64 V1.1 swaps the V1's LCD chip select (GPIO9) and IMU INT1 (GPIO46); since
1.4.5 the `amoled-1.64` target drives the chip-select signal on both pins, which
is safe because the QMI8658A keeps INT1 high-Z (see `main/board_amoled_1_64.c`).
Any other revision needs its own reviewed pin mapping and hardware tests.

## Assets and contributions

`assets/BOARD/a/` contains the runtime GIF artwork; `icons/` contains Lucide-derived
4-bit alpha icons. These checked-in packs are build inputs, not disposable build
outputs. They are sufficient to reproduce the current firmware; private editing
projects and app-only media are not needed.

When replacing an animation, update its catalog byte length and SHA-256, then
the catalog's byte length/SHA-256 in the runtime manifest. Keep JSON line endings
LF: the hashes cover exact bytes. A new semantic animation may also require
metadata in `main/taby_animation_assets.c`. Keep the runtime manifest below 16 KiB
and verify the actual SPIFFS build fits the board's partition.

## Extraction record

- Source: Hey Taby commit `6104c35aaf43f95021af9de14325e24221b5b965`.
- Firmware reports `1.0.8`; the rectangle pack is `0.3.3`, and round is
  `0.1.0-prototype`. These inherited identifiers do not imply a new public release.
- Maintainer reports both hardware implementations working. Public extraction
  validation is recorded below; no hardware flashing is part of automated checks.
- Firmware runtime C/H files are preserved. Build paths now point to the public
  packs, and component constraints match the inherited dependency lock.
- Excluded: factory data/registries/binaries, credentials, old app/runtime code,
  MQTT provisioning tools, private release tooling, and editing-project archives.
- Existing large C modules remain during extraction. New code should stay small
  by responsibility; refactor runtime modules separately with hardware evidence.
- USB is the install path. The active layout has one application slot; the unused
  recovery-layout proposal is not included and rollback-safe Wi-Fi OTA is not claimed.

### Validation checkpoint

2026-09-04, Windows, Python 3.12, ESP-IDF v5.4.2:

- Both targets built successfully from this extracted source, including their
  SPIFFS asset images. Application metadata and device-reported firmware are 1.0.8.
- Both complete installation bundles were generated and passed the installer's
  offline board/offset/size/checksum validation.
- All 84 rectangle and 27 round animations passed catalog/hash checks; all
  referenced reusable icons and both partition layouts passed validation.
- Eleven installer/serial tests passed. The serial tests use fake ports and
  cover partial replies and filtering of private INFO fields.
- A separate read-only USB INFO check succeeded against the connected device,
  which reported existing firmware 1.0.6 and assets 0.3.2. It was not reset or flashed.
- All 47 imported runtime C/H files remain byte-for-byte identical to the source.
  Existing unused-function compiler warnings remain; the build has no errors.
- These new 1.0.8 bundles have not been flashed during extraction. Visual/touch
  verification and publication of the first public release remain maintainer steps.

2026-09-05, public release installation follow-up, Windows / USB COM5:

- A separate installation workspace downloaded official v1.0.8 release ZIPs and
  validated their published SHA-256 files. The owner authorized testing the
  1.64 V1 image with a provisional V1 hardware selection.
- The device moved from 1.0.6 / assets 0.3.2 to 1.0.8 / assets 0.3.3. The public
  `install.py verify` command passed against the downloaded 1.64 bundle; INFO
  reported `amoled-1.64`, rectangle, 280 x 456, USB ready, and factory identity.
- An additional esptool digest comparison matched the downloaded bootloader,
  partition table, firmware, and assets against device flash. Comparing the
  initially blank OTA-selection image after first boot reported a mismatch:
  ESP-IDF writes the selected OTA sequence during boot. That mutable record is
  not an immutable release-image check; do not reflash it merely to match its
  initial all-0xFF image.
- The public `device.py animation` helper received acceptance for `confirmation`,
  `boxing`, and `flower_grow`. Visual and touch confirmation remain separate
  from these protocol results. The round device was not flashed in this test.
- `device.py identify` now reads the connected firmware before asking the user
  about hardware. Its reported V1 revision is inferred from the installed target,
  not an independent measurement of PCB wiring. Unknown/conflicting targets do
  not select a bundle. Fourteen installer/serial tests and both asset checks pass.
- Direct USB commands were tested. The app's MCP animation path has not been
  verified in this session; USB command acceptance must not be reported as MCP
  success. Public firmware installation does not install an MCP server.
