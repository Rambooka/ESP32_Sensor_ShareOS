# ESP32 / ESP8266 room sensors for ShareOS

Firmware for temperature/humidity sensors in several rooms of one house. Each
board reads a DHT-family or AHT20+BMP280 sensor, prints readings on serial and publishes them
over MQTT to the Mosquitto broker on a ShareOS NAS, which stores the history.
One code base builds a separate firmware per room.

GitHub: https://github.com/Rambooka/ESP32_Sensor_ShareOS (branch `main`).
User-facing instructions live in `README.md`; keep it in step with any change
to wiring, settings, LED behaviour, the tools or the per-board steps.

## Where things stand (2027-01-01)

- Released firmware: **v1.5.2** (tags `v1.0.0` to `v1.5.2`): the boards
  publish every 2.5 minutes instead of every 30 s, because the NAS could not
  hand out a day of history any more (see "The NAS side"; reported as
  https://github.com/UniqueDroid/ShareOS/issues/374, posted on the user's
  request through the GitHub API). The dense points of before age out of the
  NAS's day within 24 hours; the Day view of SensorBoard should work again
  about 8 hours after the update (2027-01-01 23:05). Not seen yet.
- **v1.6.0** (tagged and pushed 2027-01-02, commit `4e70ab6`): rules with
  days of the week, hours that begin or end at sunrise / sunset, and holds
  from the app (`POST /rules/hold`); `GET /history`; more in `/info` and on
  the board's page. With it go SensorBoard Logic 1.1.0 and Firmware Store
  1.0.3 (built, **not installed on the NAS**). All three boards run v1.6.0
  as room builds, sent from the PC 2027-01-02 about 15:55; each answered
  `/info` with the new values. The store files for the two types in use
  were built (`dist/firmware/`, not uploaded to the NAS) and v1.6.0 has a
  GitHub Release with them attached (made on the user's request). What was
  seen on `ray-office` and
  what was not: "Not yet verified on hardware".
- Earlier releases: v1.4.0 was the
  Firmware Store release (identity in flash, type builds, the board's web
  server, `tools/release.py`); v1.5.0 added the rules that switch Tuya
  devices (`src/rules.h`); v1.5.1 adds the status page on the board
  (`src/page.h`, `GET /`), the current values in `/info` and three small
  fixes in `rules.h` (a new set is written to flash before it is used; a
  switched-off rule and a rule still active after a restart report the
  right state at once).
- All three boards run v1.5.2 as **room builds**, sent from the PC on
  2027-01-01 (23:05). `ray-office` was seen publishing 151 s apart. Each answers `GET /info` and holds the approval key,
  so the apps can see them. The page was opened on all three in the Browser
  pane: `http://192.168.1.195/`, `.95/`, `.77/`.
- Store files for the two types in use are in `dist/firmware/` (not in git),
  v1.4.0 to v1.6.0: `sensorfw-esp32s3-am2302-<v>.bin` and
  `sensorfw-esp32s3-dht11-<v>.bin`. The user uploaded and approved the
  v1.4.0 pair on the NAS, and v1.5.1 as well (their report, 2027-01-01
  evening) and the v1.5.0 pair (the store's History in their screenshot);
  the v1.5.2 pair is not uploaded. v1.5.1, v1.5.2 and v1.6.0
  each have a GitHub Release with the two files attached (made on the
  user's request each time; `gh` is not installed, it went through the
  GitHub API with git's stored sign-in). The other tags have no Release
  entry.
- The Firmware Store showed the user "The Firmware Store is opened from
  ShareOS: it keeps its files in a folder of the box." with 0 sensors
  (2027-01-01, about 22:55): the page had no grant for the folders (`FS`
  was null). The cause was the user's ShareOS session: it had run out, so
  `shareos.files app_grant` failed and ShareOS opened the app without `fs`
  (`appGrant()` in `parts/web/apps.js`). Signing in again fixed it. A web
  session lasts 1 hour without use, or 7 days with "Stay logged in (7
  days)" ticked at sign-in (`parts/web/session.js`); the open ShareOS page
  keeps it alive, an app's window does not. Both our apps showed that same
  line then; from Firmware Store 1.0.2 and SensorBoard Logic 1.0.1 they say
  to sign in to ShareOS again and open the app from there.
- **Sign-ins to ShareOS were lost every few minutes** (the user, 2027-01-01
  about 23:10). A `data` question the NAS cannot answer (see "The NAS
  side") also ends every sign-in of its web interface: in a test a
  one-hour session was valid before a day of 12 series was asked and
  refused (`-32002`) during and after it. The sign-ins live in `rpcd`,
  which `shareos-supervise` starts again when it exits
  (`usr/sbin/shareos-supervise` says so); that rpcd exits was not seen on
  the box (its log would show `rpcd exited with status`). Our own dashboard
  asked exactly that question: the mould check every 5 minutes, the open
  page every minute. `tools/nas.py` now asks spans up to 2 days 4 series
  at a time (a day of 12 series: 3 calls, 33,000 points, about 40 s while
  the dense points are there; a session stayed valid through it). A
  dashboard that was started before that change has the old code until it
  is started again. SensorBoard on the NAS asked all series at once on Day
  up to 1.0.1. Added to the GitHub issue as a comment
  (2027-01-01, on the user's request; issue 374, comment 8278864903).
- **SensorBoard 1.1.0** (tag `sensorboard-v1.1.0` in the apps repository,
  on `origin/main` there; our local branch does not have it) is upstream's
  answer to that issue: a day in parts of 8 series, only the new values
  every minute, "loading …" while a period loads, and means of 5 minutes
  for a day with very many values (that last part needs ShareOS
  0.4.0-beta.8). Whether 1.1.0 is installed on the NAS is not known. Its
  changes were brought to our dashboard on 2027-01-02 (`tools/nas.py`,
  `tools/sensorboard.html`; see "Tools"), tried against the real NAS: the
  first day about 60 s (mould check and page one after the other), the
  refresh after it 13 s.
- **Our two ShareOS apps live in this repository since 2027-01-02**, under
  `shareos-apps/` (the user's decision; see "ShareOS apps in this
  repository"). They were copied from the apps repository
  (`D:\Projects\NAS\ShareOS-Apps`, local branch
  `Add_Sonsorboard_SensorFirmware`, commit `b64799d`), where five local
  commits still hold them; that copy is no longer the one to change.
  Packages built here are byte for byte the ones installed on the NAS
  (Firmware Store 1.0.2, SensorBoard Logic 1.0.1). They are not in the
  ShareOS app store; that would need a pull request to
  `UniqueDroid/ShareOS-Apps` from a fork (not asked for).
- The Firmware Store app was first committed in the apps repository on the
  local branch `Add_Sonsorboard_SensorFirmware` and **not pushed**: the user has
  no write access to that GitHub repository (`UniqueDroid/ShareOS-Apps`).
  Do not push there. The user installed 1.0.0 on the real NAS on 2027-01-01
  (their screenshot: it found `hannah-bedroom` and `lounge-room`) and
  approved the two v1.4.0 files there with the approval password (their
  report, same day). 1.0.1 (wider Versions window) and 1.0.2 (clearer
  message without folder access) are built as
  `dist/sensorboard-firmwarestore-<v>.sapp` and committed there, also only
  locally. 1.0.2 is installed on the NAS (the user's screenshot of the
  installed apps, 2027-01-01 late evening).
- **Rules that switch Tuya devices ("SensorBoard Logic")** are released with
  v1.5.0. The app `sensorboard-logic` is committed in the apps
  repository (locally, not pushed, like the Firmware Store) and built as
  `dist/sensorboard-logic-<v>.sapp`: 1.0.1 (clearer message without folder
  access) is installed on the NAS (same screenshot). See "Rules that
  switch Tuya devices" and "SensorBoard Logic".
- The user's rule runs on `hannah-bedroom` since 2027-01-01 20:23 (made in
  the app on the real NAS, which shows "on the board"): "Tun on FAN when it
  is warm", temperature above 26 °C for 5 min → Tuya plug "Hannah Heater"
  (192.168.1.129, protocol 3.3; a fan is plugged into it) on, off below
  22 °C, 17:00 to 05:00, at least 5 min on and off. It started at 20:28:30
  and the board **queried the real plug** ("was already on"). So connecting,
  the local key and the query work against a real 3.3 device; **a set
  command to a real device has not been seen yet** (the plug was on
  already). An earlier "the fan switched on" from the user was before any
  rule set was stored on that board (its serial was 0 then); the flash was
  tested and is fine. The rule stayed active over the v1.5.1 update without
  another event.
- Asked by the user, answered, not built: `tools/release.py` could also put
  the files into the store folder on the NAS and approve them (needs the
  store in a folder the `sensors` account reaches and the app released to
  it). The NAS cannot update boards by itself: a browser or the PC sends
  the file.
- Three boards are live, all S3, updated over WiFi:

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
| `src/main.cpp` | The firmware |
| `src/rules.h` | Rules and Tuya client; included once by `main.cpp` on ESP32 builds (`HAVE_RULES`) |
| `src/page.h` | `PAGE_HTML`: the page of `GET /`, one self-contained HTML text in flash |
| `secrets.ini` | WiFi, broker address, one MQTT password per room. **Not in git** |
| `secrets.example.ini` | Template for `secrets.ini` |
| `README.md` | Wiring, setup, steps for each new board, LED codes, troubleshooting |
| `tools/ota.py` | Command-line firmware update over WiFi; `update_room()` is also used by the dashboard |
| `tools/release.py` | Builds the `type-*` environments into `dist/firmware/sensorfw-<type>-<version>.bin` for the Firmware Store |
| `tools/sensorboard.py` + `.html` | Local dashboard (http://localhost:8765): values, graphs, alerts, firmware updates |
| `tools/common.py` | `load_settings()`, `load_nas()`, `MiniMqtt` (stdlib-only MQTT 3.1.1 subscriber), `read_room()` |
| `tools/nas.py` | `NasHistory`: reads the NAS's stored history the way its SensorBoard app does |
| `tools/alerts.py` | `Alerts`: limits per room, offline check, log, Windows notifications (`notify()`) |
| `tools/mould.py` | `mould_risk()`: level from the hours at 70 % / 80 % humidity in the last 24 h |
| `Dashboard.bat` | Double-click starter for the dashboard |
| `shareos-apps/` | The ShareOS apps Firmware Store and SensorBoard Logic, with the script that packs them |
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
| `FW_TYPE` | `type_id(chip, sensor)` in `tools/common.py`, e.g. `esp32s3-dht11` |
| `STORE_KEY` | `secrets.ini` `[store] key` (optional): the approval password of the Firmware Store |

A room build also writes these into the board's flash (see "Identity in
flash"). Environments named `type-<chip>-<sensor>` are **type builds** for the
Firmware Store: they get `FW_TYPE` and `FW_VERSION` only, need no
`secrets.ini`, and must not be sent to a board from the PC (the script refuses
an upload over WiFi).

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
- Publishes every 2.5 minutes (`PUBLISH_INTERVAL_MS` 150000; the user asked
  for this on 2027-01-01) the **mean of the last 30 s** (`AVERAGE_MS`;
  `meanAdd()` / `meanOf()`, one slot per read, 15 or 30 slots), with two
  decimals; rssi is averaged too. Prints
  `-> published RH=60.81 %  T=24.63 C (mean of 15, WiFi -58 dBm)`. Up to
  v1.5.1 it was every 30 s, the finest interval the NAS stores; that many
  points broke the NAS's day history (see "The NAS side"). Do not go back
  below about 2 minutes without checking that. The rules, `/info` and the
  board's page use the current 30 s means and do not wait for a publish.
- The dashboard's offline alert is "nothing heard for `offline_minutes`"
  (default 5): that is two publishes now, so do not set it below 5.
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

### Identity in flash

- `struct Identity` (magic `SID1`: room, WiFi, broker, MQTT password, approval
  key) is kept with `Preferences` (namespace `sensor`, key `identity`) on the
  ESP32s and in EEPROM on the ESP8266. Topics are built at run time with
  `topic(name)`; there is no compile-time topic prefix any more.
- A **room build** carries the values as defines and writes them to flash at
  start when they differ. A **type build** only reads them; on a board that
  never had a room build it prints `This board has no room yet...` every 5 s
  and does nothing else.
- So: the first flash of a board is always its room build over USB. Changing a
  room's WiFi, MQTT password or the approval key means a room build again
  (`tools/ota.py <room>` while the old MQTT password still works, else USB).
- Every firmware contains the text
  `SENSORFW{type=...;version=...;chip=...;sensor=...;room=...}` (`FW_MARK`);
  `room` is empty in a type build. `tools/release.py` and the app read it from
  the file. Keep its format: files already in a store are recognised by it.

### Web server on the board (port 80)

Started with ArduinoOTA the first time WiFi comes up, served in
`serviceNetwork()`. Every answer is JSON with `Access-Control-Allow-Origin: *`
and `Access-Control-Allow-Private-Network: true` (the app runs in a browser
on another origin); `OPTIONS` answers the preflight.

| Request | What it does |
| --- | --- |
| `GET /` | the status page (`page.h`): it fetches `/info`, `/history`, `/rules`, `/rules/log` from the board one after the other every 15 s and only shows them. On every board type; without rules (ESP8266) it shows values, graphs and board only |
| `GET /info` | `app: "sensorfw"`, room, type, version, build (`room`/`type`), chip, sensor, ip, mac, rssi, uptime, heap, mqtt, `key`, and the 30 s means `temperature`, `humidity`, `dewpoint`, `pressure` (`null` without a value). After v1.5.2 also `publish_in` (s until the next publish, `null` without a broker), `publish_every`, `t_low`/`t_high`/`h_low`/`h_high` (of today; `today: false` = since the start, on a board without a clock), `reads`, `read_errors`, `wifi_drops` (all since the start), `reset` (why it last started, in words) |
| `GET /history` | after v1.5.2: the last two hours in RAM, one point a minute (`HISTORY_SLOTS` 120): `step`, `age`, `temperature[]`, `humidity[]`, oldest first, `null` for a gap. Gone after a restart |
| `POST /identify` | LED blinks white quickly for 10 s (`IDENTIFY_MS`) |
| `POST /update?type=&version=&sha256=&sig=[&force=1]` | multipart firmware upload; restarts 1.5 s after a good one |

- `sig` = HMAC-SHA256(approval key, `type + "\n" + version + "\n" + sha256`)
  in lower-case hex. The board recomputes it and also hashes the file as it
  arrives. Refusals: missing values 400, no key on the board 403, wrong
  signature 403, another chip 409, another sensor without `force=1` 409,
  SHA-256 differs 400, flash errors 500.
- The page must stay read-only and load nothing from outside the board (the
  boards may have no internet, and it has no sign-in). After a change to
  `page.h`: `node --check` its script and open it on a board in the Browser
  pane, also at phone width.
- `key` in `/info` is the first 8 hex digits of HMAC-SHA256(key,
  `"sensorfw-key-id"`): enough for the app to tell "same password", useless
  for signing. Never add the key itself, or any password, to `/info`.
- The approval only says "this exact file was approved once". An older
  approved file can be sent again by anyone in the home network; that is
  accepted (home network, no TLS).
- ArduinoOTA stays, with the room's MQTT password: it is the PC's way in and
  needs no approval.

### Rules that switch Tuya devices (`src/rules.h`)

ESP32 only (`HAVE_RULES`; the ESP8266 has too little RAM and no mbedtls).
Written fresh from the protocol facts; **no code from ShareOS's GPL
`shareos-tuya.c`** (the firmware repository has no licence file). Keep it so.

- `rulesRun()` is called from `loop()` every 30 s (`RULE_INTERVAL_MS`) with
  the same means that are published: temperature, humidity, dewpoint,
  pressure, rssi (`RULE_VALUES`, the order matters).
- A rule: value, `above`/`below` a limit, the value it ends at (`back`), how
  long past the limit first, minutes of the day from/to (-1: always; may go
  over midnight), shortest on and off times, up to 2 devices at the start
  (`then`) and 2 at the end (`after`), `dry`, `enabled`. After v1.5.2 also
  `days` (bit 0 Sunday to bit 6 Saturday; for hours over midnight the day
  the hours began on counts) and, per end of the hours, sunrise or sunset
  with -720..720 minutes (`fromSun`/`toSun`, `fromOff`/`toOff`).
- Sunrise and sunset: `sunUpdate()` works them out once per local day from
  the `place` line (sunrise equation; its Python port gave London and
  Auckland times to the minute). A rule with a sun time and no place is
  refused. Rules with days or hours wait for the clock.
- A hold (`POST /rules/hold`): the devices of a rule are set as its `then`
  or `after` says and the rule switches nothing for 1 to 1440 minutes; it
  goes on judging and logs what it would have done. When the hold is over
  (or ended from the app) the part the rule is in is done once. Holds are in
  RAM only: after a restart the hold is gone and nothing is switched.
- It starts when inside its hours and past the limit; it ends when the value
  is back **or its hours are over**. Only at start and end is a device set
  (query first; a device already as wanted is left alone). A failed set is
  logged once and tried again at every check. `paused` or `dry`: only the
  event `would`.
- A new set that deletes or switches off an active rule ends it first (its
  `after` runs once, inside the web request). Rules with the same id keep
  their state over a new set.
- Kept in `Preferences` (namespace `sensor`): `rules` = the text as sent,
  `ruleact` = serial and a bit mask of the active rules, so a restart carries
  on without switching again.
- Clock: `configTzTime()` when WiFi first comes up; the time zone (POSIX
  form) comes with the rules. Rules with hours wait until the clock is set.
- Tuya local protocol, TCP 6668, versions 3.3 and 3.4 (session key
  negotiation). Talking to a device blocks the loop for up to a few seconds;
  an unreachable device costs about 2 s per check.
- Limits: 8 rules, 8 devices, data points text 96 characters, rules text
  3072 bytes (`GET /rules` reports them as `max_*`).

Rules text (what the app sends; one thing per line, names percent-encoded):

```
sensorfw-rules 1
room hannah-bedroom
serial 1798790000
tz NZST-12NZDT,M9.5.0,M4.1.0/3
paused 0
place <latitude> <longitude>                 (only when a rule uses the sun)
dev 0 <device id> <ip> <3.3|3.4> <local key as 32 hex digits> <name>
rule <id> <on> <dry> <value> <above|below> <limit> <back> <for s> <from min> <to min> <min on s> <min off s> <name>
then <rule id> <dev> {"1":true}
after <rule id> <dev> {"1":false}
days <rule id> <mask 1..127>                 (left out for every day)
sun <rule id> <-|rise|set> <min> <-|rise|set> <min>   (from, to; "-" = the time of the rule line)
```

`place`, `days` and `sun` are understood after v1.5.2 only; an older board
answers 422. `GET /rules` has `"format": 2` on a board that knows them, and
the app refuses to send them to one that does not.

Web requests (same CORS headers as the others):

| Request | What it does |
| --- | --- |
| `GET /rules` | serial, tz, paused, time, `max_*`, devices **without keys**, every rule with `state`, `active`, `pending`, `failing`, `since`, `now`, `note`. After v1.5.2 also `format` (2), `place`, `sunrise`, `sunset` (local minutes of today, `null` without a place), and per rule `days`, `from_sun`, `from_off`, `to_sun`, `to_off`, `hold` (`then`/`after`/empty), `hold_left` (s), `past` (s the value has been past the limit of a rule that has not started) |
| `GET /rules/log` | `boot` (random per start) and the last 32 events: `n`, `time`, `up`, `rule`, `what` (`rules`, `started`, `ended`, `set`, `already`, `failed`, `would`, `test`, `hold`), `value`, `note` |
| `POST /rules?serial=&sig=` | body = hex of 16 random bytes + AES-128-CTR(rules text), those bytes the first counter |
| `POST /rules/test?rule=&part=then\|after&serial=&sig=` | does one part of a rule now |
| `POST /rules/hold?rule=&part=then\|after\|none&minutes=&serial=&sig=` | after v1.5.2: holds a rule for 1..1440 minutes, `none` (minutes 0) ends a hold |

- Sign key = hex text of HMAC-SHA256(approval key, `sensorfw-rules-mac`);
  crypt key = first 16 bytes of HMAC-SHA256(approval key,
  `sensorfw-rules-enc`). `sig` = HMAC-SHA256(sign key,
  `"rules\n<room>\n<serial>\n" + body`), for a test
  `"test\n<room>\n<serial>\n" + "<rule>\n<part>"`, for a hold
  `"hold\n<room>\n<serial>\n" + "<rule>\n<part>\n<minutes>"` (a test and
  a hold share one last serial).
- Refusals: no key on the board 403, wrong signature 403, malformed 400, too
  long 413, serial not above the stored one 409 (a test: not above the last
  test's), text not understood 422 (`line N: why`), flash 500.
- `/info` has `rules`, `rules_active`, `clock` on a firmware with rules; the
  app takes the missing `rules` as "this firmware cannot run rules".
- To test without a Tuya device: a pretend plug in Python (frames as above,
  AES from `pycryptodome`) and a sender script that reads `secrets.ini`,
  both in the scratchpad. The Windows firewall blocks incoming connections
  to `C:\Python314\python.exe` on the private network; PlatformIO's Python
  is allowed, so run a small TCP relay with it on the PC's LAN address and
  the pretend plug behind it on 127.0.0.1.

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
- The NAS's history cannot hand out many points (measured 2027-01-01 with
  3 boards, 12 series at one point per 30 s). `data` for a day of 10 series
  (28,098 points) answers in 15 s; 11 or 12 series get **no answer**, and
  the CGI says 400 `invalid values` after its 60 s. That is what SensorBoard
  shows on Day as "The history cannot be read: invalid values" (the user's
  phone). Likely the answer is too big for a ubus message (1 MiB, about
  29,000 points); not checked on the box. Also: every `data` reads the whole
  26-hour file first (about 6 s even for 10 minutes of one series),
  `list`/`data` take an exclusive lock, a question the CGI gave up on still
  runs to its end, and SensorBoard up to 1.0.1 asks the whole day again
  every minute.
  A question without an answer also ends every sign-in of the web interface
  (see "Where things stand"). Never ask for more than about 25,000 points
  in one `data` call.
  Reported as https://github.com/UniqueDroid/ShareOS/issues/374; the text
  is `docs/shareos-sensors-history-report.md`. This is why the boards
  publish every 2.5 minutes from v1.5.2 on: a day of 12 series is then about
  7,000 points.
- Services > MQTT lists the latest values. Graphs are in the **SensorBoard** app
  from the NAS app store; its source is at
  `D:\Projects\NAS\ShareOS-Apps\apps\sensorboard`. It picks label and unit from
  the end of the series name (`KINDS` in `files/app.js`): `temperature`,
  `humidity`, `pressure`, `rssi`, `dewpoint`, `co2`, `battery`, `voltage` and
  more. Name any new topic to match that list.

## ShareOS apps in this repository (`shareos-apps/`)

- Layout as in the apps repository, so its build script runs unchanged:
  `shareos-apps/apps/<id>/` (`app.json`, `files/`, `CHANGELOG.md`,
  `README.md`), `shareos-apps/tools/build.py`, packages in
  `shareos-apps/dist/` (not in git: the `dist/` line of `.gitignore`).
- `tools/build.py` is upstream's file, unchanged, under GPL v2
  (`shareos-apps/COPYING`). To take a newer one, copy it again; do not edit
  it here. This repository has no licence file of its own.
- `shareos-apps/.gitattributes` keeps every file there with LF line ends.
  Git on this PC has `core.autocrlf` on; with CRLF in the files the
  packages come out different (seen when the copy was first made with
  `git archive`).
- A new version of an app: raise `version` in its `app.json`, add the
  section to its `CHANGELOG.md`, build, and the user installs the package.
- Firmware versions do not change with commits here (`FIRMWARE_PATHS`).

## Firmware Store (ShareOS app)

Source: `shareos-apps/apps/sensorboard-firmwarestore`. Files:
`app.json`, `files/index.html`, `style.css`, `app.js` (all logic), `wiring.js`
(`fwWiring(type)`: the breadboard pictures as SVG), `sha256.js`
(`fwSha256`, `fwHmacSha256`; plain JS because `crypto.subtle` does not exist
on the `http://` pages of the NAS), `icon.svg`. English only. No dependency
outside its folder except the ShareOS SDK (`/_shareos/app.js`, `theme.css`).

- A ShareOS web app has **no program on the NAS**. The browser does the work:
  the store is a folder on the NAS (`ShareOS.fs`, `<root>/firmwarestore/`
  with `store.json`, `history.json`, `firmware/*.bin`), and the browser sends
  a file from there to `http://<board>/update`. So it works only with ShareOS
  opened over `http://` from a browser in the home network.
- `ShareOS.sensors.list()` gives numbers only (device, series, value, time).
  The `ip`, `version`, `board` topics are text and never reach an app. The
  sensor list is therefore: rooms from that list, and for each room the board
  found by asking every address of the /24 for `/info` (`scan()`, run by
  `autoFind()` when a room with a value in the last 10 minutes has no board
  that answers; at most every 10 minutes for the same rooms). Addresses found
  are kept in `store.json`.
- From 1.0.3 a board's address is a link to the board's own page
  (`boardLink()`, new tab; the ShareOS app frame allows pop-ups).
- The user asked for the list to fill itself from the NAS's MQTT data; do not
  bring back a manual step. Publishing the address as a number was considered
  and dropped: the NAS would store it and SensorBoard would graph it.
- States of a file: `pending` -> `approved` / `rejected`; `approved` ->
  `revoked`; an approved file cannot be deleted. Approving asks for the
  approval password, stores only the signature and the key id (`key_id`).
  `change()` reads `store.json` again before every write.
- New board or sensor type: add it to `BOARDS` / `PARTS` in `wiring.js` (pin
  rows, where 3V3, GND, GPIO 4 and 5 are) and to `CHIPS` / `PARTS` in
  `app.js`, next to the tables named under "Update safety check".
- Checks before calling a change done: `node --check` on the three scripts,
  `python shareos-apps/tools/build.py --check`, and the page loaded
  in the browser with the console read. `python shareos-apps/tools/build.py
  sensorboard-firmwarestore` writes
  `shareos-apps/dist/sensorboard-firmwarestore-<v>.sapp`.
- To try it without the NAS, write a stand-in server in the scratchpad: it
  serves the app's `files/` under `/sensorboard-firmwarestore/`, the real
  `/_shareos/app.js` and `theme.css` from the ShareOS source, and answers
  `POST /_shareos/cgi/fs` (`roots`, `mkdir`, `open`, `delete`),
  `GET`/`PUT /_shareos/cgi/file?t=<ticket>`, `POST /_shareos/cgi/sensors`
  (`list`) and `/_shareos/cgi/status`. Open it with
  `?fs=<32 hex digits>&user=<name>`. Pretend boards on local ports are added
  in the app's settings as `127.0.0.1:<port>`.
- Made-up firmware files for pretend boards must never be approved with the
  real approval key: keep them in a store with a test key. To approve the
  real file in a test without typing the key, sign it in a helper script that
  reads `secrets.ini`.

## SensorBoard Logic (ShareOS app)

Source: `shareos-apps/apps/sensorboard-logic`. Files:
`app.json` (permissions `files`, `sensors`, `tuya`, `status`),
`files/index.html`, `style.css`, `app.js` (all logic), `sha256.js` (copy of
the Firmware Store's), `aes.js` (`slAesCtr`, AES-128-CTR in plain JS),
`icon.svg`. `PROPOSAL.md` and `SHAREOS-REQUEST.md` are the design papers.

- It is only the config page: the rules run on the boards. The browser sends
  them to `http://<board>/rules`, so the same `http://`-at-home limit as the
  Firmware Store.
- Files in the personal folder: `smarthome/sensorboard-logic.json` (rules per
  room, board addresses, devices added by hand, `sent` = serial and digest of
  what a board got), `smarthome/sensorboard-logic-log.json` (events collected
  from the boards). It reads TuyaPulse's `smarthome/tuya_devices.json`
  (`name`, `room`, `ip`, `devId`, `key`, `proto`, `dp`) and, for board
  addresses, `firmwarestore/store.json`; it writes neither.
- From 1.1.0 a rule may have a second device (`rule.more`, one entry:
  `device`, `then`, `after`; `parts(rule)` lists both), days of the week
  (`rule.days`, left out for every day) and hours that begin or end at
  sunrise / sunset (`hours.from_sun`, `from_off`, `to_sun`, `to_off`; the
  clock times are kept beside them). The place of the house (`cfg.place`,
  latitude and longitude) is set in the settings and sent only with rules
  that use the sun.
- **Hold** asks the board to hold a rule (`holdRule()`); it needs the rules
  on the board and `format >= 2`.
- **Timeline** tab: the values of one sensor from `ShareOS.sensors.data()`
  (24 hours or 7 days), the limits of its rules, and per rule a lane with
  the times it was active, taken from the collected log (`tlPeriods()`:
  `started`/`ended`, `hold`, `failed`). The log has gaps (32 events on a
  board, collected only while the app is open): a period without its start
  or end in the log is drawn faded and not counted.
- "On the board" means: the digest of the rules text (without the serial)
  equals the one stored at the last send, and the board reports that serial.
- The approval password is asked once per page visit, checked against the
  key id in `/info`, and kept in a variable only.
- Time zone: `ZONES` maps the browser's zone name to the POSIX form; an
  unknown zone is sent as a fixed offset without daylight saving (settings
  has a field to set it by hand).
- A board serves one caller at a time and a browser sometimes holds a spare
  connection open, so an answer can take seconds: `poll()` asks twice and
  keeps a board that answered in the last 90 s. The Firmware Store still has
  one try of 4 s; that may be why `ray-office` was missing there once.
- Checks and stand-in: as for the Firmware Store. The stand-in also answers
  `POST /_shareos/cgi/tuya` (`status`), `sensors` `data`, and holds a
  `tuya_devices.json`. A pretend board on a second local port can serve the
  page of `page.h` and answer the rules requests with a test password. To
  send to a real board from the test page without the approval password
  passing through a tool call, let the stand-in serve it once on 127.0.0.1
  and assign it to `pass` in the page.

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
  or `{"op": "data", "ids", "from", "to"}` (at most 16 ids per call; `read()` takes 4 per call for spans up to
  2 days, see "The NAS side"). Answers:
  up to 2 days every point `[t, value]` (`step` 0), up to 100 days hourly, else
  daily `[t, mean, min, max]`. From ShareOS 0.4.0-beta.8 a span up to 2 days
  with more than 12,000 points comes as means of 5 minutes (`step` 300, same
  row form), and `"step": 300` in the question asks for them; `_all()` then
  asks the parts it already has again, so all series have one step. `"step"`
  is only sent when it is 300: older versions were not tried with it.
  A read that ends now is kept (`kept`), and the next one asks only from
  120 s before its end and adds that (`_new()`, as SensorBoard 1.1.0 does):
  this serves the page's minute refresh and the mould check. A changed
  series list, another step in the answer or a gap of 12 hours reads the
  whole period again; an earlier period is always read whole and not kept.
  Needs the SensorBoard app installed on the NAS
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
- The first history request after a start reads the whole day (up to a
  minute on the NAS as it is now); the page shows "Loading the history"
  until then. While a chosen period loads, `#when` says "loading …", the
  graphs are dimmed (`busy()`), the minute refresh is skipped, and an answer
  for a period the user has left is dropped (`asked`).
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

- **Secrets:** never commit `secrets.ini`, never put WiFi or MQTT passwords or
  the approval key (`[store] key`) in
  any tracked file, the README, a commit message or a chat reply. Before a
  commit, check that no password string is staged. The repo is on GitHub.
- **Git:** commit and push only when asked. Pushes go to `origin main`. If a
  push hangs, it is waiting on a GitHub sign-in window; stop it and ask the user
  to push. A push that ends with "Empty reply from server" is a passing
  network fault: try again after a few seconds.
- **ShareOS apps:** our two apps (`sensorboard-firmwarestore`,
  `sensorboard-logic`) are changed in `shareos-apps/` of this repository
  and follow its Git rule above. The built `shareos-apps/dist/*.sapp` is
  what the user installs on the NAS by hand.
- **The apps repository (`D:\Projects\NAS\ShareOS-Apps`): never push it**,
  never open a pull request for it and never push a tag: it belongs to
  `UniqueDroid/ShareOS-Apps` and the user has no write access. Its local
  branch `Add_Sonsorboard_SensorFirmware` holds the apps as they were on
  2027-01-02; do not change them there any more.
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

- v1.6.0: `ray-office` ran it first as an uncommitted build (`v1.5.2+`,
  2027-01-02 12:05, rules empty again afterwards). Seen there after 3.6
  hours: the page with graphs, lowest and
  highest, comfort line, countdown, counts and restart reason; `/history`
  full; sunrise 06:05 and sunset 20:43 for Auckland. With a **dry** rule and
  a made-up device: a sun rule without place refused (422), a hold with a
  wrong signature refused (403), hold at start, ended from the app, hold at
  end running out after its minute; each logged `hold` and `would`. Not
  tried: a hold that really switches a device, a hold over a new rule set or
  a restart, a rule inside sun hours or limited to some days actually
  starting, the `past` countdown, any of it from the app on the real NAS
  (Logic 1.1.0 and Firmware Store 1.0.3 were tried against a pretend box
  and board only; the timeline's bars with made-up log entries), the other
  chip types, the restart reason text on the ESP8266.

- Rules: seen working on `ray-office` (2027-01-01) against a pretend plug on
  the PC, protocol 3.3 and 3.4: start, end by value, end by hours, retry
  after "not reachable", try from the app, pause sent from the app,
  refusal of a wrong signature and of an old serial, an active rule over a
  restart, ending a deleted or switched-off rule. The app did all of it from
  the Browser pane against that board. **The pretend plug was written from
  the same reading of the protocol as the client, so a real Tuya device may
  still behave differently**: against the real plug only the query has been
  seen (see "Where things stand"). The `would` event of a dry rule was seen
  later the same day. Not run: rules on the
  C3 and the 38-pin ESP32 (compile only), daylight-saving change, a rule
  waiting for the clock, two devices in one rule. The app on the real NAS
  read TuyaPulse's real file and sent a rule (the user's screenshot);
  `ShareOS.tuya.status` ("Read state") there has not been reported.
- Firmware Store, seen working (2027-01-01): `ray-office` found by the app's
  search, took a signed type build through the app and came back; refused a
  wrong signature, a wrong key, a damaged file, another chip and another
  sensor without `force`. Not tried: `force=1` (a real sensor change), a type
  build on a board without identity, the ESP8266 code path (EEPROM, BearSSL;
  it compiles). On the real NAS the user has uploaded and approved files;
  an update sent to a board from there has not been reported yet.
- The wiring pictures: the S3 pin rows match the user's boards; the rows of
  the C3 SuperMini, the 38-pin ESP32 and the NodeMCU are drawn from their
  usual layout and the app says so.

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
