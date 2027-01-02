# ESP32 / ESP8266 room sensors for ShareOS

Temperature and humidity sensors (and optionally air pressure) for several
rooms, built from one code base.
Each board is an ESP32-S3 dev kit, an ESP32-C3 SuperMini, a classic 38-pin
ESP32 or an ESP8266 NodeMCU, with an AM2302 (DHT22), DHT11 or AHT20+BMP280
sensor. It joins WiFi
and publishes its readings over MQTT to the Mosquitto broker on a
[ShareOS](https://github.com/UniqueDroid/ShareOS) NAS, which keeps the history.

## Rooms

| Room | Build target |
| --- | --- |
| Ray's office | `ray-office` |
| Hannah's bedroom | `hannah-bedroom` |
| Master bedroom | `master-bedroom` |
| Rumpus room | `rumpus-room` |
| Spare bedroom | `spare-bedroom` |
| Lounge room | `lounge-room` |

The build target is also the device name on the NAS and the MQTT topic name.

## Hardware

- ESP32-S3-N16R8 dev kit (DevKitC-1 style, two USB-C sockets marked COM and USB),
  an ESP32-C3 SuperMini, a classic 38-pin ESP32 or an ESP8266 NodeMCU V3
  (see [Board type](#board-type))
- AM2302 / DHT22 sensor, a DHT11 module, or an AHT20+BMP280 module
  (see [Sensor type](#sensor-type))

### Sensor wiring

| AM2302 pin | Wire to ESP32-S3 pin | Purpose |
| --- | --- | --- |
| 1 VCC | 3V3 | Sensor power (3.3 V) |
| 2 DATA | GPIO 4 (marked `4`) | Single-wire data, read every 2 s |
| 3 | not connected | Unused on the AM2302 |
| 4 GND | GND | Ground |

A DHT11 module (for example Jaycar XC4520) has three pins and its own pull-up:

| DHT11 module pin | Wire to ESP32-S3 pin |
| --- | --- |
| `S` (signal) | GPIO 4 |
| middle pin (+) | 3V3 |
| `-` | GND |

A bare DHT11 (four pins, for example Surplustronics MOD0660) is wired like the
AM2302 above: pin 1 to 3V3, pin 2 to GPIO 4, pin 3 not connected, pin 4 to
GND, counted from the left with the grille facing you. It has no pull-up of
its own: put a resistor of 4.7 k to 10 k between pin 1 and pin 2.

An AHT20+BMP280 module uses I2C and needs **two** data wires:

| AHT20+BMP280 pin | Wire to ESP32-S3 pin | On a NodeMCU |
| --- | --- | --- |
| `VDD` | 3V3 | `3V` |
| `GND` | GND | `G` |
| `SDA` | GPIO 4 | `D2` |
| `SCL` | GPIO 5 | `D1` |

The pins are the same GPIO numbers on every board. The module has its own
pull-up resistors.

### Pins the firmware uses

| ESP32-S3 pin | Used for | Notes |
| --- | --- | --- |
| 3V3 | Power to the sensor | |
| GND | Ground to the sensor | |
| GPIO 4 | Sensor data (AM2302, DHT11) or I2C SDA (AHT20+BMP280) | `DHT_PIN` / `I2C_SDA_PIN` in `src/main.cpp` |
| GPIO 5 | I2C SCL (AHT20+BMP280 only) | `I2C_SCL_PIN` in `src/main.cpp` |
| GPIO 43 (`TX`), GPIO 44 (`RX`) | Serial output on the **COM** socket | 115200 baud, also used for flashing |
| GPIO 19, GPIO 20 | Serial output on the **USB** socket | Native USB, same text as COM |
| GPIO 48 | Onboard RGB status LED | Set by `RGB_LED_PIN` in `src/main.cpp` |

Everything else is free.

### Choosing a different data pin

| Pins | Use for the sensor? | Why |
| --- | --- | --- |
| 1, 2, 4–18, 21, 38–42, 47 | Yes | Ordinary GPIO |
| 0, 3, 45, 46 | No | Strapping pins, read at power-up to choose the boot mode |
| 19, 20 | No | Native USB |
| 43 (`TX`), 44 (`RX`) | No | Serial and flashing |
| 35, 36, 37 | No | Taken by the 8 MB PSRAM on N16R8 modules |
| 48 | No | Onboard RGB LED on most of these boards |

### Notes

- Power the sensor from **3V3, not 5V**. On 5V the data line sits at 5 V, which
  the ESP32 pins do not tolerate.
- A bare sensor needs a 4.7k–10k pull-up resistor from DATA to 3V3. Sensors on a
  small breakout board already have one.
- To use a different pin, change `DHT_PIN` at the top of `src/main.cpp`.

## One-time setup on the PC

1. Install [PlatformIO](https://platformio.org/install) (the VS Code extension
   or the command-line tool).
2. Copy `secrets.example.ini` to `secrets.ini`.
3. In `secrets.ini`, fill in `[wifi]` with the network name and password. It
   must be a 2.4 GHz network; the ESP32-S3 has no 5 GHz radio.
4. Check `[mqtt]` has the NAS address and port (1883 by default).
5. For the [Firmware Store](#firmware-store-on-the-nas): set `[store] key` to
   a long password of your own. It is the **approval password**: every board
   gets it with its first flash, and the store asks for it when a firmware is
   approved. Without it a board takes updates from the PC only.

`secrets.ini` is in `.gitignore`. Never commit it.

## Steps for each new board

1. **Wire the sensor** to the board as in the table above.

2. **Add the device on the NAS.** Open the NAS web page, go to
   Services > MQTT > Add device:
   - Name: the room's build target, exactly, e.g. `lounge-room`
   - Kind: "Sensor: own values only"
   - Password: leave empty, the NAS makes one

   The NAS shows the password once. Copy it before closing the panel.

3. **Put the password in `secrets.ini`** next to the room under `[rooms]`:

   ```ini
   [rooms]
   lounge-room = the-password-from-the-nas
   ```

4. **Plug the board in** by its **COM** socket and note the COM port Windows
   gives it (Device Manager > Ports). If no port appears, use the **USB** socket
   instead.

5. **Flash it**, naming the room:

   ```
   pio run -e lounge-room -t upload
   ```

   With more than one board plugged in, add `--upload-port COM4` (your port).

6. **Check it on serial:**

   ```
   pio device monitor -b 115200
   ```

   A working board prints:

   ```
   AM2302 sensor "lounge-room" ready, joining WiFi "..."
   WiFi connected, IP 192.168.1.x
   MQTT connected to 192.168.1.199:1883
   RH=60.8 %  T=24.6 C
     -> published RH=60.80 %  T=24.60 C  DP=16.51 C (mean of 1, WiFi -58 dBm)
   ```

7. **Check it on the NAS.** On Services > MQTT the device shows "connected" and
   its `temperature` and `humidity` appear under Values.

8. **Label the board** with its room name. The boards look identical and each
   one only works as the room it was flashed for.

After that the board only needs USB power. It reconnects by itself after a power
cut or a WiFi dropout.

## Updating a board over WiFi

Once a board runs this firmware and is on WiFi, new firmware can be sent to it
without a USB cable. The very first flash of a board always needs USB.

The easy way is the dashboard (see [Tools](#tools)): its Firmware section has an
Update button per room. From the command line:

```
python tools/ota.py --list           # rooms, online or not, IP address, WiFi signal
python tools/ota.py lounge-room      # build and send the firmware for one room
python tools/ota.py --all            # every room that is online
```

The tool finds the board's address by itself (each board publishes it to the
broker), builds that room's firmware, sends it, and waits until the board
reports back online.

- A board only accepts an update with its own room's password (the MQTT password
  from `secrets.ini`), so firmware for one room cannot land on another.
- Before sending, the tool compares what the board reports about itself with
  what `platformio.ini` builds for its room:
  - **Another chip** (the board says `ESP32-S3`, the room is set to
    `c3_supermini`): nothing is sent. Correct `extends` for the room.
  - **Another sensor type** (the board runs `AM2302` firmware, the room is set
    to `aht20_bmp280`): nothing is sent unless you say it is intended, with
    `python tools/ota.py <room> --force` or the second question the dashboard
    asks. That is the normal route after swapping a room's sensor.
  - A board with firmware older than v1.1.0 does not report these, so it
    cannot be checked; the tool says so and sends.
- The first time, Windows may ask whether to let Python through the firewall.
  Allow it on private networks, or the upload stops with "No response from
  device".
- During the update the status LED is lit steadily (white on the RGB LED), then
  the board restarts by itself.
- An upload sometimes fails on the first try; the tool tries a second time by
  itself.

### Firmware versions

Every firmware carries a version, taken from git when it is built. A board
prints it on serial at start and publishes it; the dashboard and
`python tools/ota.py --list` show it next to the version this PC would build.

| Version | Meaning |
| --- | --- |
| `v1.0.0` | built from the commit with the git tag `v1.0.0` |
| `v1.0.0-2-g1a2b3c4` | two firmware changes after that tag, at commit `1a2b3c4` |
| ends in `+` | built with firmware changes that were not committed |
| `not reported` | a board with firmware from before versions existed |

Only changes to the firmware itself count (`src/`, `scripts/`,
`platformio.ini`); changing the README or the tools leaves the version alone.
To name a new version, tag the commit and push the tag:

```
git tag v1.1.0
git push origin v1.1.0
```

Then update the boards, so they report the new name.

Without the tool, PlatformIO does the same when given the board's IP address in
place of a COM port:
`pio run -e lounge-room -t upload --upload-port 192.168.1.95`.

## Firmware Store on the NAS

The ShareOS app **SensorBoard Firmware Store** keeps the firmware on the NAS and
sends it to the boards from the browser: one row per firmware type, approval
before anything is sent, an Update button per sensor, and a history of every
step. Its source is in this repository under
[`shareos-apps/apps/sensorboard-firmwarestore`](shareos-apps/apps/sensorboard-firmwarestore);
build its `.sapp` as [`shareos-apps/README.md`](shareos-apps/README.md) says
and install it under APPS > Store > Install package.

How the pieces fit:

- **A board keeps who it is in its own flash**: room name, WiFi, broker and the
  room's MQTT password, and the approval password. They get there with the
  first flash of the room over USB (`pio run -e <room> -t upload`) and stay
  through every later update.
- **The store's firmware is built per type, not per room.** A type is chip and
  sensor, for example `esp32s3-dht11`. Such a file holds no room and no
  password, so one file serves every room of that type and is safe to keep on
  the NAS.
- **A board takes a file from the store only if it was approved.** Approving in
  the app asks for the approval password and signs the file's type, version
  and SHA-256 with it. The board checks that signature and the SHA-256 of what
  arrives itself. A file for another chip is refused always, one for another
  sensor type unless the app sends it as an intended change.

Making the files for the store:

```
python tools/release.py --list      # the types, and which rooms use them
python tools/release.py             # build the types the rooms use
python tools/release.py --all       # every type
```

The files land in `dist/firmware/sensorfw-<type>-<version>.bin`. The tool
refuses to build from uncommitted firmware changes (version ending in `+`);
`--dev` builds such a trial file anyway. Then, in the app: **Upload firmware**,
choose the files, and approve them under Firmware > Versions.

The sensor list of the app fills itself with every room that sends values to
the NAS, and the app looks for each room's board in the home network. What the
app needs for that:

- Boards with firmware **v1.4.0 or newer**. A board with older firmware sends
  values but does not answer the store: update it from the PC once
  (`python tools/ota.py <room>`).
- ShareOS opened with `http://` (not `https://`) in a browser at home: the
  browser carries the file from the NAS to the board, and the boards only
  speak plain HTTP.

What each board answers on port 80:

| Request | Answer |
| --- | --- |
| `GET /` | a page for a browser: the values, the board, and the rules with what they did (from v1.5.1). From v1.6.0 also graphs of the last two hours, lowest and highest of today, how the air feels, the time until the next values are sent, failed readings, WiFi drops and why the board last started |
| `GET /info` | room, firmware type, version, chip, sensor, address, WiFi signal, running time, the current values |
| `GET /history` | the last two hours of temperature and humidity, one point a minute, from the board's memory (from v1.6.0) |
| `POST /identify` | blinks the status LED for 10 seconds, to find the board |
| `POST /update?type=&version=&sha256=&sig=` | takes the firmware file if the signature and the SHA-256 are right, then restarts |
| `GET /rules`, `GET /rules/log` | the board's rules and how each stands; what the rules did since the board started |
| `POST /rules?serial=&sig=`, `POST /rules/test?...`, `POST /rules/hold?...` | new rules, a try of one rule, or holding a rule by hand for a while (from v1.6.0); all only with a signature made with the approval password |

Updates from the PC (`tools/ota.py`, the dashboard) keep working as before and
need no approval: they are protected by the room's MQTT password.

## Rules: a board switches a Tuya device

A board with an ESP32 can switch Tuya devices (SmartLife plugs, fans, lights)
from its own values: *when the temperature goes above 26 °C, switch the fan
on; when it is back below 20 °C, switch it off; only between 17:00 and 05:00.*
The rules run on the board, which talks to the device over the home network,
so they go on working while the NAS and the PC are off.

The rules are set up in the ShareOS app **SensorBoard Logic** (source in
[`shareos-apps/apps/sensorboard-logic`](shareos-apps/apps/sensorboard-logic)): it takes the devices
from the TuyaPulse app, has an editor for the rules, sends them to the board
and shows how each rule stands and what it did. A rule can switch two
devices, run only on some days of the week, and begin or end at sunrise or
sunset; the app can hold a rule on or off for a while and draws a timeline of
the values with the times each rule was active. Days, sun times and holds need
firmware v1.6.0.

- To see what a board is doing without the NAS, open `http://<its address>/`
  in a browser at home (for example `http://192.168.1.95/`): the page shows
  the values, every rule with its state, and what the rules did since the
  board started. It only shows things; rules are changed in the app.
- A board checks its rules every 30 seconds against the mean of its last 30
  seconds of readings.
- A rule starts when the value is past its limit inside its hours, and ends
  when the value is back past a second value **or its hours are over**. At
  the start and at the end the board sets the device; in between it leaves
  it alone. A device that does not answer is tried again at every check.
- Rules with hours need the time: the board takes it from the internet (NTP).
- What it needs: firmware v1.5.0 or newer on an ESP32 board (not the
  ESP8266), the approval password on the board (`[store] key`, as for the
  Firmware Store), and Tuya devices with the local protocol 3.3 or 3.4 and a
  fixed address.
- A board holds 8 rules for 8 devices. The rules, with the local keys of
  their devices, are kept in the board's flash and survive an update.
- Rules travel encrypted and signed with keys made from the approval
  password; the board gives no local key back.

## Tools

Three Python programs in `tools/`. They need Python 3 and nothing else installed.
The dashboard and the update tool read `secrets.ini` and sign in to the broker
as the rooms themselves; `release.py` builds the files for the
[Firmware Store](#firmware-store-on-the-nas).

### Dashboard

Double-click **`Dashboard.bat`** in the project folder, or run:

```
python tools/sensorboard.py
```

It opens a page in the browser (http://localhost:8765) and keeps running until
its window is closed (or Ctrl+C). Starting it a second time just opens the page
of the one already running.

- **Current values** per room, with online/offline, the time of the last value,
  the board's IP address and WiFi signal.
- **Graphs** for day, week, month and year, one per kind of value with every
  room in it. `‹` and `›` step back and forward. Click a room in the legend to
  hide or show its line. With one room shown, the band is lowest to highest.
- **Table** under each graph on request: lowest, mean, highest and latest.
- **CSV** downloads the recorded values of the period shown.
- **Mould risk** per room, on its card; see [Mould risk](#mould-risk) below.
- **Alerts**: warns when a room passes a limit you set, a board goes offline
  or a room's mould risk is high; see [Alerts](#alerts) below.
- **Firmware**: each board's chip, sensor type and firmware version, whether
  that version is the one this PC would send ("current" or "update
  available"), and buttons to update one room or all online rooms over WiFi,
  with the progress shown on the page.

**Where the graphs get their history.** Without further setup, the graphs show
only what this program recorded while it was running (kept in
`tools/data/sensorboard.db`): they start empty and have gaps for the times it
was off. To show the full history the NAS keeps, give the dashboard a NAS
account:

1. On the NAS, install the **SensorBoard** app (Apps > Store), if it is not
   there yet. The dashboard reads the history the same way that app does.
2. On the NAS, create a user for the dashboard; see
   [Creating the user in ShareOS](#creating-the-user-in-shareos) below.
3. Add it to `secrets.ini`:

   ```ini
   [nas]
   user = sensors
   password = THE_ACCOUNT_PASSWORD
   ```

4. Start the dashboard again. The line above the graphs then says
   "History from the NAS"; if the NAS cannot be read it says why, and the
   graphs fall back to the PC's own recordings.

#### Creating the user in ShareOS

Sign in to the NAS web interface as an administrator.

1. Go to **Shares > User** and click **New user**.
2. Fill in the form:

   | Field | Value |
   | --- | --- |
   | User name | `sensors` (lower-case letters, digits and `_`) |
   | Full name | anything, for example `MQTT Sensors` |
   | Role | User |
   | Personal folder | none |
   | Storage limit | 0 |
   | Password, Repeat | a password of its own; it goes into `secrets.ini` |
   | May log in to the web interface | **on** |
   | Files: personal folder and shares | **on** |
   | May create own cloud sync jobs | off |
   | Groups | none |

3. Click **Create**.
4. Go to **Apps > Installed**, click **User** on the SensorBoard app and either
   leave "All users with web access" on or pick the `sensors` user. **Save**.

Both switches matter. Without "May log in to the web interface" the NAS
refuses the sign-in. Without "Files" the sign-in works but the NAS refuses the
history, and the dashboard reports "the NAS sensors service answered HTTP 403".

"Files" lets the account see shares it has rights to. Give this account no
rights to any share, and no groups that have some, so it can read the sensor
values and nothing else.

A day shows every stored value, week and month show hourly means, a year daily
means, as the NAS stores them. The day is fetched whole once after the start,
which can take up to a minute; after that only the new values are fetched every
minute. While another period is loading, the page says "loading …" and dims the
graphs. The dashboard signs in once and then keeps a
permit from the NAS (good for 8 hours, renewed by itself) in memory only. If the
NAS refuses the account, it does not try again until restarted, because the NAS
locks an account for 10 minutes after 5 wrong passwords.

The page is served to this PC only and has no sign-in.

#### Mould risk

Mould needs a damp surface for a long time, not a short peak after a shower.
So the dashboard looks at each room's humidity over the last 24 hours and
counts the hours at or above 70 % and 80 %:

| Mould risk | Last 24 hours |
| --- | --- |
| low | less than 3 hours at 70 % or more |
| raised | 3 hours or more at 70 % or more |
| high | 12 hours or more at 70 % or more, or 6 hours or more at 80 % or more |
| very high | 12 hours or more at 80 % or more |

The room's card shows the level and, when it is not low, the hours behind it.
A room needs 6 hours of values before it gets a level. It is worked out again
every 5 minutes.

The sensor measures the air in the middle of the room. On a cold wall, behind
furniture or at a window the air is cooler and so more humid than that, which
is why 70 % in the room already counts. Take it as a hint where to look and to
air or heat more, not as a measurement of mould. A sensor that reads too high
gives a risk that is too high: compare it with another sensor before acting on
one room that stands out.

The level is worked out by the dashboard, so it is not on the NAS. The NAS's
SensorBoard shows the dew point the boards send.

#### Alerts

The dashboard watches the rooms while it is running and raises an alert when:

- **a value passes a limit**: temperature or humidity above or below what you
  allow, or a WiFi signal weaker than you allow;
- **a board goes offline**: the broker reports it gone, or it has sent nothing
  for a number of minutes (5 unless you change it; 0 switches this off);
- **the NAS cannot be reached** from this PC for a minute and a half;
- **a room's mould risk is high** or very high (can be switched off).

An alert shows as a red box at the top of the page, on the room's card and as a
number in the browser tab's title. A new alert also gives a Windows
notification, so the page does not have to be open, only the dashboard running.

Set the limits in the **Alerts** section of the page:

- The row "All rooms" holds the limits for every room. Empty means no limit.
- A room's own row replaces single values of it: with 70 for all rooms and 90
  in one room's row, that room alerts above 90. A greyed number in a room's row
  is the value it takes from "All rooms".
- **Save** applies them; alerts follow within 10 seconds.
- **Send a test notification** shows one right away. If none appears, look in
  Windows Settings > System > Notifications: notifications from "Windows
  PowerShell" must be allowed (the dashboard sends them through it) and "Do not
  disturb" must be off.

An alert is raised once and stays until its cause is gone; a value has to come
back inside the limit by a little (0.3 °C, 1 % humidity, 2 dBm) before it ends,
so a value sitting right at the limit does not alert again and again. "Recent"
lists the last alerts and when they ended.

Rooms without a board yet ("never seen") never alert. The settings are kept in
`tools/data/alerts.json` on this PC. There are no alerts while the dashboard is
not running; the NAS's own SensorBoard app has limits of its own for that.

### Firmware over WiFi

`tools/ota.py`, described under
[Updating a board over WiFi](#updating-a-board-over-wifi).

## Board type

Every room is built for the ESP32-S3 dev kit unless told otherwise. For a room
on another board, add an `extends` line below that room in `platformio.ini`:

```ini
[env:spare-bedroom]
extends = c3_supermini
```

| `extends` | Board |
| --- | --- |
| none (default) | ESP32-S3-N16R8 dev kit |
| `c3_supermini` | ESP32-C3 SuperMini (for example Jaycar XC5100) |
| `esp32_38pin` | Classic ESP32 dev board, 38 pin, ESP-WROOM-32 (for example Surplustronics MOD0840) |
| `nodemcu_8266` | NodeMCU V3 with an ESP8266 (ESP-12 module, CH340) |

It can be combined with `custom_sensor` for a room.

How the boards differ:

| | ESP32-S3 dev kit | ESP32-C3 SuperMini | ESP32 38 pin | NodeMCU V3 (ESP8266) |
| --- | --- | --- | --- | --- |
| Sensor data pin | GPIO 4 | GPIO 4 (next to `3.3`) | GPIO 4 | GPIO 4, marked **`D2`** |
| Sensor power | 3V3 and GND | `3.3` and `G` | 3V3 and GND | `3V` and `G` |
| USB | USB-C, sockets COM and USB | one USB-C | one micro USB (CP2102) | one USB (CH340) |
| Status LED | RGB, GPIO 48 | single blue LED, GPIO 8 | single blue LED, GPIO 2 | single blue LED, GPIO 2 (`D4`) |
| Pins to avoid for the sensor | see the table above | 2, 8, 9, 18–21 | 0, 2, 5, 12, 15 (strapping), 1, 3 (serial), 6–11 (flash), 34–39 (input only) | `D3`, `D4`, `D8` (strapping), `D0`, `RX`, `TX`, `SD*`/`CLK`/`CMD` (flash) |

On the NodeMCU the pins are marked `D0`–`D8`, not with GPIO numbers. The sensor
goes on **`D2`**, which is GPIO 4. Do not use the pin marked `D4`.

- If flashing a C3 SuperMini fails to connect, hold its `BOOT` button while
  plugging in the USB cable, flash, then press `RST`.
- If flashing a 38-pin ESP32 stops at `Connecting....`, hold its `IO0` (boot)
  button until the upload starts. If Windows shows no COM port for it, install
  the CP210x driver.
- The 38-pin ESP32 has its pin labels on the underside only.
- If Windows shows no COM port for a NodeMCU V3, install the CH340 driver.

## Sensor type

Every room is built for an AM2302 unless told otherwise. For a room with a
different sensor, add a `custom_sensor` line below that room in
`platformio.ini`:

```ini
[env:spare-bedroom]
custom_sensor = dht11
```

| `custom_sensor` | Sensor | Accuracy |
| --- | --- | --- |
| `am2302` (default) or `dht22` | AM2302 / DHT22 | ±0.5 °C, ±2–5 % RH, 0–100 % RH |
| `dht11` | DHT11 | ±2 °C, ±5 % RH, 20–80 % RH |
| `aht20_bmp280` | AHT20+BMP280 module (I2C) | ±0.3 °C, ±2 % RH, plus air pressure ±1 hPa |

A room with an AHT20+BMP280 also publishes `sensors/<room>/pressure`, so a
`pressure` series appears for it on the NAS. If only the pressure chip fails to
answer, temperature and humidity are still sent.

Changing a room from an AM2302 to an AHT20+BMP280 needs the extra `SCL` wire,
the `custom_sensor` line, and a reflash. The room keeps its name, password and
history.

Then flash the room again. A board built for the wrong sensor type prints
nonsense values or read errors: a DHT11 on a board built for an AM2302 prints
only `ERROR: no response from AM2302 on GPIO 4`. The name is printed on the
sensor's back. The first serial line names the type the board
was built for, e.g. `DHT11 sensor "spare-bedroom" ready`.

## Adding another room

1. Add a line `[env:new-room]` at the bottom of `platformio.ini`.
2. Add `new-room =` under `[rooms]` in `secrets.ini`.
3. Follow the steps for a new board above.

Names may use small letters a–z, digits, `-` and `_`, and must start with a
letter.

## What a board sends

The sensor is read every 2 seconds (an AHT20+BMP280 every second) and each
reading is printed on serial. What is published every 2.5 minutes is the **mean
of the last 30 seconds of readings**, not a single reading, so the graphs are
smooth: 15 readings with an AM2302, DHT22 or DHT11, 30 with an AHT20+BMP280.
The WiFi signal is averaged the same way. Published as plain retained numbers:

| Topic | Example |
| --- | --- |
| `sensors/<room>/temperature` | `24.63` (°C) |
| `sensors/<room>/humidity` | `60.81` (% RH) |
| `sensors/<room>/dewpoint` | `16.52` (°C), worked out from temperature and humidity |
| `sensors/<room>/pressure` | `1013.25` (hPa, AHT20+BMP280 only) |
| `sensors/<room>/rssi` | `-58` (WiFi signal in dBm) |
| `sensors/<room>/ip` | the board's IP address (text; the NAS does not store it) |
| `sensors/<room>/version` | the firmware version, for example `v1.0.0` (text as well) |
| `sensors/<room>/board` | the chip: `ESP32-S3`, `ESP32-C3`, `ESP32` or `ESP8266` (text) |
| `sensors/<room>/sensor_type` | the sensor the firmware is built for, for example `AM2302` (text) |
| `sensors/<room>/status` | `online`, or `offline` once the board drops off |

Up to v1.5.1 the boards published every 30 seconds, the finest interval the
NAS stores. With three boards that made the NAS's history too slow: the Day
view of SensorBoard stopped working. Every 2.5 minutes is a fifth of the
points and still plenty for a room. The rules on a board and the board's own
page do not wait for it: they use the current values.

- The **dew point** is the temperature at which the room's air would start to
  form condensation. A surface colder than that (a window, an outside wall)
  gets wet. It says how much water is in the air regardless of the room's
  temperature, so it is the better value for comparing rooms.
- The DHT sensors cannot be read faster than every 2 seconds: asked sooner,
  they hand back the previous value.
- The published values have two decimals because a mean moves in smaller steps
  than the sensor's 0.1. The sensor is not more accurate for it (an AM2302 is
  good to about ±0.5 °C and ±2-5 % RH).
- Right after a start the first values go out at once, as the mean of what has
  been read so far, and the mean fills up over the next 30 seconds.
- A read the sensor did not answer is left out of the mean. If the sensor stays
  silent for 30 seconds, nothing is published until it answers again.

`rssi` is how strongly the board receives the WiFi: closer to 0 is stronger.
Around -50 is excellent, -70 is fine, and below about -80 the connection gets
unreliable, so the board wants to be nearer the access point. SensorBoard graphs
it as "WiFi signal" in dBm.

## Status LED

The onboard RGB LED shows what the board is doing:

| LED | Meaning |
| --- | --- |
| Red, blinking slowly | No WiFi |
| Yellow, blinking quickly | WiFi connected, MQTT broker not connected |
| Green, steady and dim | Connected to WiFi and the broker |
| Blue flash | A reading was just published (every 2.5 minutes) |
| Magenta flash | The sensor did not answer |
| White, blinking quickly for 10 seconds | "Blink its LED" in the Firmware Store, to find the board |

The ESP32-C3 SuperMini, the 38-pin ESP32 and the NodeMCU have one blue LED and
no colours, so they show the same states as patterns:

| LED | Meaning |
| --- | --- |
| Slow blink (1 per second) | No WiFi |
| Fast blink | WiFi connected, MQTT broker not connected |
| Dark | Connected to WiFi and the broker |
| Short flash | A reading was just published (every 2.5 minutes) |
| Long flash (1 second) | The sensor did not answer |

Settings at the top of `src/main.cpp`:

- `LED_BRIGHTNESS` (0–255) sets how bright the status colours are on the RGB
  LED. `0` switches the LED off altogether on any board, which may suit a
  bedroom.
- `RGB_LED_PIN` is 48 on most of these boards. If the LED stays dark, try 38.
  Some boards also have an open solder jumper marked `RGB` next to the LED that
  must be bridged before the LED works.

## Troubleshooting

| Serial output | Meaning |
| --- | --- |
| `ERROR: no response from AM2302 on GPIO 4` | Sensor wiring, missing pull-up, wrong pin, or wrong `custom_sensor` for that room. A single one now and then is harmless; that reading is skipped. |
| `ERROR: no response from AHT20+BMP280 on I2C ...` | Check `SDA` and `SCL` are not swapped and the module has power. |
| Never prints `WiFi connected` | Wrong WiFi name or password, or a 5 GHz-only network. |
| `MQTT connect failed (state -2)` | Broker not reachable: check it is switched on and saved on the NAS, and the address in `secrets.ini`. |
| `MQTT connect failed (state 4)` or `(state 5)` | Wrong password, or the device name on the NAS does not match the build target. |
| Build stops with `No MQTT password for room ...` | That room has no password in `secrets.ini` yet. |
| `This board has no room yet. Flash its room once over USB` | The board got a type build before it ever got a room. Flash `pio run -e <room> -t upload` once. |

## Project layout

| File | Purpose |
| --- | --- |
| `platformio.ini` | Settings shared by all rooms, one `[env:<room>]` line per room, and each room's board and sensor type |
| `secrets.ini` | WiFi, broker address and one MQTT password per room (not in git) |
| `secrets.example.ini` | Template for `secrets.ini` |
| `scripts/room_config.py` | Passes the chosen room's settings into the build, so a board only carries its own password |
| `src/main.cpp` | The firmware |
| `src/rules.h` | The rules and the Tuya client, part of the firmware on ESP32 boards |
| `src/page.h` | The page a board shows at `http://<its address>/` |
| `tools/sensorboard.py`, `tools/sensorboard.html` | Dashboard on the PC: current values, graphs, firmware updates |
| `tools/ota.py` | Sends firmware to rooms over WiFi |
| `tools/release.py` | Builds the firmware files for the Firmware Store, one per type |
| `tools/nas.py` | Reads the history the NAS keeps, for the dashboard |
| `shareos-apps/` | The two ShareOS apps (Firmware Store, SensorBoard Logic) and the script that packs them |
| `tools/alerts.py` | The dashboard's alerts: limits, offline check, Windows notifications |
| `tools/mould.py` | Mould risk of a room from its last 24 hours of humidity |
| `tools/common.py` | Settings and the small MQTT client the tools share |
