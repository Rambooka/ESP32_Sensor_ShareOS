# ESP32 / ESP8266 room sensors for ShareOS

Firmware for temperature/humidity sensors in several rooms of one house. Each
board reads a DHT-family or AHT20+BMP280 sensor, prints readings on serial and publishes them
over MQTT to the Mosquitto broker on a ShareOS NAS, which stores the history.
One code base builds a separate firmware per room.

GitHub: https://github.com/Rambooka/ESP32_Sensor_ShareOS (branch `main`).
User-facing instructions live in `README.md`; keep it in step with any change
to wiring, settings, LED behaviour, the tools or the per-board steps.

## Where things stand (2026-12-31)

- Released firmware: **v1.3.1** (tags `v1.0.0` to `v1.3.1`).
- Three boards are live, all S3, all on v1.3.1 and updated over WiFi:

  | Room | Sensor | IP | COM port when on USB |
  | --- | --- | --- | --- |
  | `ray-office` | AM2302 | 192.168.1.195 | COM4 |
  | `hannah-bedroom` | AM2302 | 192.168.1.95 | COM6 |
  | `lounge-room` | DHT11 (bare, 4 pins, 8.2 k pull-up) | 192.168.1.77 | COM7 |

  The IPs come from DHCP and can change; `python tools/ota.py --list` shows the
  current ones.
- `master-bedroom`, `rumpus-room`, `spare-bedroom`: no board
  yet. Their NAS devices and passwords exist and the broker accepts them. Each
  new board needs one USB flash as its room; after that it updates over WiFi.
- `hannah-bedroom` reads about 86 % humidity where `ray-office` reads about
  65 %. Not looked into: could be the room or that sensor. Compare the two
  sensors side by side before trusting it.
- `lounge-room`'s DHT11 read about 83 % humidity on the desk where
  `ray-office` read about 68 %: more than the DHT11's ±5 %. Not looked into.
- Ask which sensor is on a new board before flashing. `lounge-room` was first
  flashed as AM2302 and printed only `no response from AM2302 on GPIO 4`: a
  DHT11 does not answer a DHT22 request at all.
- The user plans to move the rooms to AHT20+BMP280 modules later. That means
  `custom_sensor = aht20_bmp280` per room and an update with `--force`
  (see "Update safety check").
- Remote access was looked at, not built: the boards do not need Tailscale.
  With Tailscale on the NAS, the NAS (broker, SensorBoard) is reachable from
  away. ShareOS starts it without subnet routes, so the boards themselves are
  not, and WiFi updates need the PC at home.

## Layout

| File | Purpose |
| --- | --- |
| `platformio.ini` | Shared settings in `[env]`, board sections, one `[env:<room>]` per room |
| `scripts/room_config.py` | Pre-build script: turns the room, sensor type and `secrets.ini` into `-D` defines |
| `src/main.cpp` | The whole firmware (single file) |
| `secrets.ini` | WiFi, broker address, one MQTT password per room. **Not in git** |
| `secrets.example.ini` | Template for `secrets.ini` |
| `README.md` | Wiring, setup, steps for each new board, LED codes, troubleshooting |
| `tools/ota.py` | Command-line firmware update over WiFi; `update_room()` is also used by the dashboard |
| `tools/sensorboard.py` + `.html` | Local dashboard (http://localhost:8765): values, graphs, alerts, firmware updates |
| `tools/common.py` | `load_settings()`, `load_nas()`, `MiniMqtt` (stdlib-only MQTT 3.1.1 subscriber), `read_room()` |
| `tools/nas.py` | `NasHistory`: reads the NAS's stored history the way its SensorBoard app does |
| `tools/alerts.py` | `Alerts`: limits per room, offline check, log, Windows notifications (`notify()`) |
| `tools/mould.py` | `mould_risk()`: level from the hours at 70 % / 80 % humidity in the last 24 h |
| `Dashboard.bat` | Double-click starter for the dashboard |
| `.claude/launch.json` | Starts the dashboard for the Browser pane (`sensorboard`, port 8765) |

## Build, flash, monitor

PlatformIO is installed but **not on PATH**. Use the full path:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
& $pio run -e ray-office                               # build one room
& $pio run -e ray-office -t upload --upload-port COM4  # flash
& $pio device monitor -p COM4 -b 115200                # serial
```

- Over WiFi (boards already running this firmware): `python tools/ota.py <room>`
  (`--list` shows rooms, status, IP; `--all` updates every online room). It
  reads the board's IP from `sensors/<room>/ip`, runs the upload, retries once
  and waits for the board to report back. Underneath it is the same upload command
  with the board's IP address as `--upload-port`. PlatformIO switches to
  `espota` by itself; `room_config.py` adds `--auth=<room's MQTT password>`
  when the port is not a COM port. The IP is on the NAS under Services > MQTT
  (Devices list) or on serial. Do not use `.local` names: mDNS discovery is
  unreliable on this PC. If it ends with "No response from device", the Windows
  firewall is blocking Python's incoming connection.
- Always pass `-e <room>`. Plain `pio run` builds only `default_envs`
  (`ray-office`).
- A first build of a new board type takes minutes; later builds ~25 s. Run
  builds with a long timeout.
- Never run two `pio` builds of this project at the same time.
- Each board's USB chip gets its own COM number (seen so far: COM4, COM6, COM7). List
  ports before flashing and never assume the previous one:
  `Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'"`.
- **Flash only the room the user named for the board that is plugged in.** A
  board flashed as the wrong room publishes under the wrong name.
- To read serial without the interactive monitor, open the port with
  `System.IO.Ports.SerialPort` (115200, `DtrEnable`/`RtsEnable` false), read for
  20-45 s, and close it. Leaving it open blocks the next upload.

There are no unit tests. Verifying a change means: build the affected rooms,
and for behaviour changes flash a connected board and read its serial output.
Say plainly when something was only compiled and not run on hardware.

## How per-room builds work

The PlatformIO environment name **is** the room: it is the MQTT user name, the
MQTT client id, the topic segment and the device name on the NAS. Names must
match `^[a-z][a-z0-9_-]{0,31}$` (the NAS rule; the build script enforces it).

`scripts/room_config.py` runs before every build and defines:

| Define | From |
| --- | --- |
| `DEVICE_NAME` | the environment name |
| `SENSOR_DHT_TYPE` or `SENSOR_AHT20_BMP280`, and `SENSOR_NAME` | `custom_sensor` in `platformio.ini` |
| `WIFI_SSID`, `WIFI_PASSWORD` | `secrets.ini` `[wifi]` |
| `MQTT_HOST`, `MQTT_PORT` | `secrets.ini` `[mqtt]` |
| `MQTT_PASSWORD` | `secrets.ini` `[rooms]`, the line for this room only |
| `FW_VERSION` | `firmware_version()` in `tools/common.py` (git) |

The build stops with a clear message if the room has no password, the name is
invalid or the sensor type is unknown. Each firmware carries only its own MQTT
password, by design: the broker limits a device to `sensors/<its name>/#`, so a
lost board gives away nothing else. Do not change this to a table of all rooms
compiled into every firmware.

### Rooms

`ray-office`, `hannah-bedroom`, `master-bedroom`, `rumpus-room`,
`spare-bedroom`, `lounge-room`. All are on the S3 board with an AM2302,
except `lounge-room`, which has a DHT11 (`custom_sensor = dht11`).

To add a room: add `[env:<name>]` to `platformio.ini`, add the device on the
NAS (Services > MQTT > Add device, kind "Sensor: own values only"), put the
password the NAS shows into `secrets.ini` under `[rooms]`. The NAS shows a
password once only.

### Per-room options

```ini
[env:spare-bedroom]
extends = c3_supermini     ; board, default is the S3 dev kit
custom_sensor = dht11      ; sensor, default is am2302
```

`custom_sensor`: `am2302` (default), `dht22` (same), `dht11`, `aht20_bmp280`
(I2C module; also publishes air pressure).

| `extends` | Board | PlatformIO board | Notes |
| --- | --- | --- | --- |
| none | ESP32-S3-N16R8 dev kit, 16 MB flash, 8 MB octal PSRAM | `esp32-s3-devkitc-1` | Two USB-C sockets: COM (CH343) and USB (native) |
| `c3_supermini` | ESP32-C3 SuperMini (Jaycar XC5100), 4 MB | `esp32-c3-devkitm-1` | One USB-C, native USB |
| `esp32_38pin` | Classic ESP32, ESP-WROOM-32, 38 pin (Surplustronics MOD0840), 4 MB | `esp32dev` | Micro USB via CP2102, no native USB |
| `nodemcu_8266` | NodeMCU V3, ESP8266 (ESP-12), 4 MB | `nodemcuv2`, platform `espressif8266` | USB via CH340; pins marked `D0`-`D8` |

A board section must override `board`, `board_upload.flash_size`,
`board_build.partitions` and `board_build.arduino.memory_type`, because `[env]`
holds the S3 values (`qio_opi` only exists for the S3). `esp32_38pin` also sets
`build_flags =` empty to drop the USB CDC flags. `nodemcu_8266` switches
`platform` to `espressif8266` (core 3.1.2) as well; the partition and
memory-type lines of `[env]` are ignored there.

To add another board: add a section like those, give it an LED branch with a
`CHIP_NAME` in `main.cpp`, add its `board` to `CHIP_OF_BOARD` in
`tools/common.py`, document it in the README's Board type table, and
test-build one room on every board type.

To test-build another board type or sensor without changing the project: copy
`platformio.ini` to the scratchpad, add `extends = ...` / `custom_sensor = ...`
under one room that has no board yet (`spare-bedroom`), build that room, copy
the file back and check `git status` shows it unchanged.

## Firmware behaviour (`src/main.cpp`)

- The sensor code is one `#ifdef SENSOR_AHT20_BMP280` / `#else` block giving
  `sensorBegin()` and `sensorRead(rh, degC, hPa)`; `hPa` is `NAN` when there is
  no pressure value. A new sensor type goes there, in the `SENSORS` table of
  `scripts/room_config.py` and in `SENSOR_NAMES` of `tools/common.py`.
- AHT20+BMP280: I2C on **SDA GPIO 4, SCL GPIO 5** on every board (NodeMCU `D2`,
  `D1`). AHT20 gives temperature and humidity; BMP280 (0x77, else 0x76) gives
  pressure. A missing BMP280 only drops the pressure value.
- DHT sensor data on **GPIO 4** on every board (`DHT_PIN`); on the NodeMCU that pin
  is marked `D2`. Sensor power from 3V3,
  never 5V: the data line would sit at 5 V.
- Reads every 2 s with a DHT-family sensor, every 1 s with the AHT20+BMP280
  (`READ_INTERVAL_MS`), and prints each reading: `RH=60.8 %  T=24.6 C`. The
  user asked for 1 s sampling; a DHT gives a new value every 2 s at most (the
  Adafruit library returns its cached value sooner), so 2 s is the limit there.
- Publishes every 30 s (`PUBLISH_INTERVAL_MS`) the **mean of the last 30 s**
  (`AVERAGE_MS`; `meanAdd()` / `meanOf()`, one slot per read, 15 or 30 slots),
  with two decimals; rssi is averaged too. Prints
  `-> published RH=60.81 %  T=24.63 C (mean of 15, WiFi -58 dBm)`. 30 s is the
  finest interval the NAS stores, so publishing faster gains nothing.
- The loop never blocks for long: WiFi reconnects by itself, MQTT is retried
  every 5 s with a 3 s socket timeout. Keep new code non-blocking.
- A failed sensor read puts `NAN` in its slot and is left out of the mean; with
  no valid reading in 30 s nothing is published. One failed read right when
  WiFi/MQTT connects is normal. The first publish after connecting uses what
  has been read so far.
- Serial: with `ARDUINO_USB_CDC_ON_BOOT=1` (S3, C3) `Serial` is native USB and
  `Serial0` is the UART, and every line goes to both. On the classic ESP32
  and the ESP8266 there is only `Serial` (UART). Guard any `Serial0` use with
  `#if ARDUINO_USB_CDC_ON_BOOT`; print through `out()` / `outf()`.
- OTA: `ArduinoOTA` is started the first time WiFi comes up and handled in
  `serviceNetwork()`. Its password is the room's MQTT password, so a board
  refuses firmware built for another room. Every board type must keep two app
  partitions (the `default*.csv` tables and the 4 MB ESP8266 layout do).
- Arduino core is 2.0.17 (platform `espressif32` 6.9.0): `neopixelWrite()`
  drives the RGB LED, no extra library.
- The ESP8266 is a different core: wrap anything ESP32-only in
  `#ifdef ESP8266` / `#else` (so far only the WiFi header and the LED pin).
  It has 80 KB RAM; keep buffers small.

### MQTT

Plain numbers, retained, QoS 0:

| Topic | Payload |
| --- | --- |
| `sensors/<room>/temperature` | `24.63` (°C), mean of 30 s |
| `sensors/<room>/humidity` | `60.81` (% RH), mean of 30 s |
| `sensors/<room>/dewpoint` | `16.52` (°C), `dewPoint()` (Magnus) of the two means; a number, so the NAS stores it and SensorBoard shows it as dew point |
| `sensors/<room>/pressure` | `1013.25` (hPa), mean of 30 s, only with `aht20_bmp280` |
| `sensors/<room>/rssi` | `-58` (WiFi signal, dBm), mean of 30 s, whole number |
| `sensors/<room>/ip` | the board's IP address, published on connect; text, so the NAS ignores it |
| `sensors/<room>/version` | `FW_VERSION`, published on connect; text. Must never look like a plain number, or the NAS stores it as a value |
| `sensors/<room>/board` | `CHIP_NAME` (`ESP32-S3`, `ESP32-C3`, `ESP32`, `ESP8266`), on connect; text |
| `sensors/<room>/sensor_type` | `SENSOR_NAME` (`AM2302`, `DHT22`, `DHT11`, `AHT20+BMP280`), on connect; text |
| `sensors/<room>/status` | `online`; last will sets `offline` |

`mqtt.state()` on a failed connect: `-2` broker unreachable, `4` bad
user/password, `5` not authorized.

### Status LED

| State | S3 (RGB, GPIO 48) | C3 (GPIO 8, active low) / ESP32 38 pin (GPIO 2, active high) / NodeMCU 8266 (GPIO 2, active low) |
| --- | --- | --- |
| No WiFi | red, slow blink | slow blink |
| WiFi, no broker | yellow, fast blink | fast blink |
| Connected | green, steady, dim | dark |
| Published | blue flash | short flash |
| Sensor did not answer | magenta flash | 1 s flash |

The LED kind is chosen by chip (`ESP8266`, `CONFIG_IDF_TARGET_*`). `LED_BRIGHTNESS` 0
turns the LED off on any board. GPIO 48 is confirmed on the user's S3 boards.

## The NAS side (ShareOS)

- Broker: Mosquitto on the NAS at 192.168.1.199:1883, no TLS, home network only.
- ShareOS source is on this PC at `D:\Projects\NAS\ShareOS`. The parts that
  matter here: `src/shareos-core/usr/sbin/shareos-sensors` (what counts as a
  value, history) and `src/shareos-core/usr/sbin/shareos-mqtt` (ACLs).
- A value is any number published below `sensors/<device>/`; the series name is
  the rest of the topic. JSON objects of numbers and ESPHome-style
  `.../sensor/<name>/state` topics are accepted too.
- At most one point per series per 30 s is kept. History: single values 31 days,
  hourly min/avg/max 25 months, daily for good.
- Services > MQTT lists the latest values. Graphs are in the **SensorBoard** app
  from the NAS app store; its source is at
  `D:\Projects\NAS\ShareOS-Apps\apps\sensorboard`. It picks label and unit from
  the end of the series name (`KINDS` in `files/app.js`): `temperature`,
  `humidity`, `pressure`, `rssi`, `dewpoint`, `co2`, `battery`, `voltage` and
  more. Name any new topic to match that list.

## Tools (`tools/`)

- Standard library only; do not add pip dependencies. Run with the system
  `python` (3.14 here).
- The tools sign in to the broker **as each room** (user = room, password from
  `secrets.ini`) with a different client id than the board (`pc-<room>-<hex>`),
  which may read `sensors/<room>/#`. There is no account that reads all rooms.
- The dashboard records values itself into `tools/data/sensorboard.db` (not in
  git), at most one point per series per 30 s; retained messages are shown but
  not recorded. The graphs use these recordings only as the fallback.
- NAS history (`tools/nas.py`), used when `secrets.ini` has `[nas] user` and
  `password` (optional `url`, `apps_url`): `POST http://<nas>/ubus`
  `session login` + `shareos.me bind`, then `shareos.files app_grant
  {app: "sensorboard"}` gives a grant (8 h); with it
  `POST http://<nas>:8081/_shareos/cgi/sensors?g=<grant>` with `{"op": "list"}`
  or `{"op": "data", "ids", "from", "to"}` (at most 16 ids per call). Answers:
  up to 2 days every point `[t, value]` (`step` 0), up to 100 days hourly, else
  daily `[t, mean, min, max]`. Needs the SensorBoard app installed on the NAS
  and released to the account. The grant also opens that account's folders:
  keep it in memory only. A refused sign-in must not be retried (the NAS locks
  an account for 10 minutes after 5 wrong passwords).
- The NAS account needs web login **and the "Files" switch on**: with Files off
  the sign-in and the grant work, but the sensors service answers 403
  (`app_grant_perm` wants `files_allowed`). Works against the real NAS with the
  account `sensors` (2026-12-30).
- The dashboard binds to 127.0.0.1 and has no sign-in. `POST /api/ota` starts a
  firmware update, so it only accepts requests with this page's `Origin` and
  the `X-Sensorboard` header; keep that check. The same check guards
  `POST /api/alerts` (save settings) and `POST /api/alerts/test`.
- Alerts (`tools/alerts.py`): `watch()` in `sensorboard.py` calls
  `Alerts.check()` every 10 s with the rooms of `/api/state`. Settings in
  `tools/data/alerts.json` (`limits["*"]` for all rooms, a room's entry
  overrides single min/max values), log in the SQLite table `alerts`. Limits
  exist for `temperature`, `humidity`, `rssi` (`LIMIT_KINDS`, each with a
  margin the value must come back by before the alert ends). Offline:
  status `offline`, or nothing heard for `offline_minutes`; a room that was
  never seen does not alert. Active alerts ride along in `/api/state`
  (`alerts`). Notifications are Windows toasts sent through PowerShell under
  PowerShell's own app id, so Windows lists them as "Windows PowerShell"; the
  texts go in by environment variable and are escaped there.
- Mould risk (`tools/mould.py`): `watch_mould()` in `sensorboard.py` takes the
  day's humidity from `History.graphs("day")` (NAS, else own recordings) every
  5 minutes and puts `{level, hours70, hours80, covered, text}` per room into
  `/api/state` (`mould`). Levels and thresholds are in the module's docstring
  and the README table; keep the two in step. `mould_alert` in the alert
  settings raises an alert at "high" and above. It is the dashboard's own
  judgement and is not published to the broker.
- A test copy of the dashboard shares `tools/data` with the user's running one:
  limits saved while testing land in the user's `alerts.json`, and alerts
  raised there show real notifications on their screen. Put the settings back
  when done.
- Chart colours: a room's colour is its position in `platformio.ini` (slots 1-8
  of the palette in the page's CSS), never its rank among the visible lines.
- To look at the dashboard, start `sensorboard` from `.claude/launch.json` in
  the Browser pane. The user often has their own copy running on port 8765
  (from `Dashboard.bat`); a second start on that port only opens the page of
  the running one, which still has the old Python code. Then test with
  `python tools/sensorboard.py --port 8770 --no-browser`, and stop only that
  copy afterwards (by its port). Tell the user to restart theirs to get
  changes to the `.py` files; the `.html` is read fresh on every page load.
- **After any change to `sensorboard.html`: load the page in the browser and
  read the console before committing.** A duplicate `const` once stopped the
  whole page and was pushed, because only the Python side had been tested.
  `node --check` on the page's script catches that kind of error in a second.
- The first history request after a start takes about 4 s (NAS sign-in), later
  ones 1-2 s; the page shows "Loading the history" until then.
- To test `tools/nas.py` without the NAS, write a small stand-in HTTP server
  in the scratchpad that answers `/ubus` and `/_shareos/cgi/sensors` in the
  formats above.

## Update safety check

`update_room()` in `tools/ota.py` compares the board's retained `board` and
`sensor_type` with `room_build(room)` (`tools/common.py`, parsed from
`platformio.ini`) before building: another chip is always refused, another
sensor type needs `force` (`--force`, or the dashboard's second confirm, sent
as `force: [rooms]` in `POST /api/ota`). Boards that report neither are not
checked. Three tables must stay in step when a board or sensor is added:
`CHIP_NAME` in `main.cpp`, `CHIP_OF_BOARD` and `SENSOR_NAMES` in
`tools/common.py` (the build script takes the sensor name from there).

## Firmware version

`firmware_version()` in `tools/common.py` is used by the build script and by
the tools, so a board's version can be compared with what this PC would build:
`git describe --tags --match "v[0-9]*"` of the last commit that touched
`FIRMWARE_PATHS` (`src`, `scripts`, `platformio.ini`), plus `+` when those have
uncommitted changes. Consequences:

- Flash boards from a **committed** tree, or they report a `+` version and the
  dashboard shows "update available" for ever.
- To try a firmware change on hardware before releasing it, send the
  uncommitted build to one board (it reports `vX.Y.Z+`), check what it
  publishes, then commit, tag and update all boards.
- A release is a tag `vMAJOR.MINOR.PATCH` on a firmware commit, pushed with
  `git push origin <tag>`. Create and push tags only when the user asks.
- Release order: build every board type, commit, `git tag -a vX.Y.Z`, check
  `firmware_version()` prints the tag, push `main` and the tag, update the
  online boards (`python tools/ota.py <rooms>`), then `--list` to see that
  each reports the new version.
- Docs or tools commits do not change the version and need no board update.

## Rules

- **Secrets:** never commit `secrets.ini`, never put WiFi or MQTT passwords in
  any tracked file, the README, a commit message or a chat reply. Before a
  commit, check that no password string is staged. The repo is on GitHub.
- **Git:** commit and push only when asked. Pushes go to `origin main`. If a
  push hangs, it is waiting on a GitHub sign-in window; stop it and ask the user
  to push. A push that ends with "Empty reply from server" is a passing
  network fault: try again after a few seconds.
- **Passwords the user types in chat** (it happened with the NAS account): put
  them into `secrets.ini` and nowhere else, and do not repeat them.
- **C++ brace style:** opening brace of a *function* on its own line; braces of
  `if`, `else`, `for`, `while` stay on the same line.

  ```cpp
  static void updateLed()
  {
    if (x) {
      ...
    } else {
      ...
    }
  }
  ```

- **Files the user created:** look at the content before deleting or
  overwriting, and stop if it is not what was expected.
- The ESP32 boards only do 2.4 GHz WiFi; the PC itself may be on a 5 GHz
  network name, which the boards cannot join.
- The six room passwords were typed in from screenshots; the broker accepts
  all six (the tools sign in as each room). If a board still prints
  `MQTT connect failed (state 4)`, the room's password was changed on the NAS:
  set a new one there and in `secrets.ini`, then flash over USB (the WiFi
  update password is the same one, so the old firmware would refuse it).

## Not yet verified on hardware

- The C3 SuperMini, 38-pin ESP32 and NodeMCU ESP8266 builds compile but have
  never run on a real board (LED pin and polarity, flashing, WiFi range are assumptions).
- Updating over WiFi (OTA) works on both S3 boards (2026-12-30); not tried on
  the C3, 38-pin ESP32 or ESP8266.
- Alerts: a limit alert was raised and ended with the real boards
  (2026-12-31). The offline paths were tested with made-up rooms only, no
  board was unplugged. Windows accepted a test notification; whether it was
  shown on screen was not seen.
- The update safety check has only run with matching boards. The refusal for
  another chip and the `--force` / second-confirm route for another sensor
  type were tested with the upload stubbed out, never against a real mismatch.
- NAS history: day and week were seen in the page with real data. The NAS has
  only held values since 2026-12-30, so month and year were seen with made-up
  data from a stand-in only.
- No AHT20+BMP280 has been read; only AM2302 sensors and one DHT11
  (`lounge-room`, 2026-12-31) have been used.
