# SensorBoard Logic: proposal

Status: proposal, 2027-01-01. Nothing is built. It comes from reading the
ShareOS, TuyaPulse and sensor firmware source; nothing was tried on a box or
a board.

Decided so far (2027-01-01): **the rules run on the ESP32 sensor boards**,
and the board itself sends the request to the Tuya device. The ShareOS app
is the page where rules are made and sent to the boards.

## What it is

A sensor value switches a smart-home device, the way ifttt.com connects a
trigger to an action:

> If the humidity in `hannah-bedroom` stays above 70 % for 5 minutes, switch
> the ceiling fan on. Switch it off again when it is back below 65 %.

Two parts:

| Part | Where | What it does |
| --- | --- | --- |
| Rules in the firmware | the ESP32 / ESP8266 sensor boards (project `ESP32_Sensor_ShareOS`) | Keeps the rules in flash, checks them against its own readings, talks to the Tuya device |
| SensorBoard Logic | ShareOS app `sensorboard-logic` | Config page: make rules, send them to a board, see what each board is doing |

Why on the board:

- It works with no browser open, and also while the box is off or restarting.
- The board has the value first, every 1 or 2 seconds, so a rule reacts
  within seconds.
- ShareOS needs no change. A web app has no program on the box, and its
  scheduled tasks cannot receive settings from the app's page (see
  `SHAREOS-REQUEST.md`; that request is no longer needed for this design).

What it costs:

- A board uses **its own readings only**. "Humidity in the bathroom switches
  the fan in the hall" works; "bathroom humidity and bedroom temperature
  together" does not. The broker lets a board read only its own topics, and
  that stays so.
- The firmware has to speak the Tuya protocol itself.

## A rule

| Part | What it says | Example |
| --- | --- | --- |
| If | one of the board's values above or below a limit | `humidity` above 70 |
| Back | the value at which the rule ends; the gap stops flapping | 65 |
| For | how long the value must stay past the limit first | 5 minutes |
| Only | a time-of-day window (optional; the board would fetch the time by NTP, which it does not do today) | 07:00 to 22:00 |
| Then | set data points on one or more devices | fan: `"1": true`, `"3": "2"` |
| After | what to set when the rule ends (optional) | fan: `"1": false` |
| Minimum on / off | shortest time before the device is switched again | 10 minutes |
| Hold after manual | pause when someone switched the device by hand | 60 minutes |

Values a rule can use: `temperature`, `humidity`, `dewpoint`, `rssi`, and
`pressure` on a board with the AHT20+BMP280. They are the 30-second means the
board publishes, so a rule sees the same numbers as SensorBoard.

"Set data points" is deliberate: Tuya devices differ. A plug switches with
data point 1, many lights with 20, a fan controller has one for on/off and
another for the speed. The rule editor asks the device for its status and
lists the data points it reports, so the user picks from what the device has.

The app keeps all rules in one file, grouped by room:

```json
{
  "rooms": {
    "hannah-bedroom": {
      "rules": [
        {
          "id": "r1",
          "name": "Fan when humid",
          "enabled": true,
          "if": { "value": "humidity", "above": 70, "back": 65, "for_minutes": 5 },
          "only": { "from": "07:00", "to": "22:00" },
          "then": [ { "device": "bf0123456789abcdef", "set": { "1": true } } ],
          "after": [ { "device": "bf0123456789abcdef", "set": { "1": false } } ],
          "min_on_minutes": 10,
          "min_off_minutes": 10,
          "hold_after_manual_minutes": 60
        }
      ]
    }
  }
}
```

## The firmware part

### Tuya from the board

- Local protocol over TCP 6668 with the device's local key, no cloud: 3.3
  first (AES-128-ECB, CRC32), then 3.4 (session key, HMAC-SHA256). The ESP32
  core has AES and SHA-256 (mbedtls); the ESP8266 has them in BearSSL.
- Three requests are enough: read the data points, set data points, and the
  session start of 3.4.
- One short connection per request with a time limit of a few seconds, like
  the MQTT connect, so readings and publishing go on.
- ShareOS has a compact C program for the same protocol
  (`src/shareos-tuya/shareos-tuya.c`, 377 lines, GPL-2.0-only) and a fake
  device for tests (`tests/fake-tuya.py`). It is the reference for the frame
  layout. Copying code from it would put the firmware under the GPL; see
  "Open questions".

### Rules on the board

- Kept in flash next to the identity: at most 8 rules and 8 devices a board
  (address, device id, local key, protocol version).
- Checked each time a new 30-second mean is ready.
- Before it switches, the board reads the device's state. A state nobody on
  the board set means someone switched by hand: the rule holds for the time
  set.
- A device that does not answer is tried again at the next round, never in a
  loop. The state is rebuilt from the readings after a restart.
- A rule never stops the board from measuring and publishing.

### New requests on the board's web server

| Request | What it does |
| --- | --- |
| `GET /rules` | the rules, the devices **without keys**, and for each rule its state (waiting, active since, held, device does not answer) |
| `POST /rules?sig=` | replaces rules and devices; refused without a valid signature |
| `POST /rules/test?sig=` | runs the Then part of one rule once, to see that the board reaches the device |
| `GET /rules/log` | the last events since the start (fired, ended, held, failed), kept in memory |

### Keeping it safe

- Whoever can change the rules can switch the devices. So `POST /rules` takes
  only a body signed with the **approval password** the board already holds
  for firmware updates (HMAC-SHA256, as for `/update`).
- The local keys of the Tuya devices must not cross the home network in the
  clear, and the board has no TLS. The app encrypts the body with a key made
  from the approval password (AES in plain JavaScript, because the browser's
  own crypto is not available on the box's `http://` pages). The board never
  gives a key back.
- A number per rule set, so an old signed body cannot be sent again later.
- ArduinoOTA and the firmware update stay as they are.

### What else changes in the firmware

- Version 1.5.0. The firmware types stay the same: rules are settings, not
  part of the build, so the Firmware Store needs no change.
- `GET /info` gains the number of rules and whether one is active.
- LED: one more colour while a rule is active is possible; not needed.
- Optional: publish each switched device as a number, for example
  `sensors/<room>/fan` = 0 or 1. The box would store it and SensorBoard
  would show when the fan ran, next to the humidity.
- Size: the S3 firmware uses 13 % of its flash, the 4 MB boards 64 %, the
  ESP8266 34 % of flash and 41 % of its RAM. The ESP32 boards have room; the
  ESP8266 comes last and may get fewer rules.

## The app: a config page

English, in the look of the other ShareOS apps, nothing from outside its
folder. Like the Firmware Store it talks to the boards straight from the
browser, so it works with ShareOS opened as `http://` at home.

**Rooms.** One card per sensor board, found the same way as in the Firmware
Store (rooms from the box's sensor values, the board by its `/info`). Each
card shows the values right now, the rules on the board with their state,
and whether the rules on the board are the ones in the app's file.

**Rule editor.** Pick the value, type the limit, pick a device, pick the
data points from what the device reports. The rule is shown as one plain
sentence before it is saved.

**Send to board.** Asks for the approval password, encrypts and signs the
rules of that room and sends them. Nothing reaches a board without it.

**Try now.** The board runs the Then part once. This tests the real path:
board to device.

**Devices.** The Tuya devices from TuyaPulse's file, with their data points
right now and the rules that use them. Devices are added in TuyaPulse.

**Log.** What the boards report (fired, ended, held, failed), collected while
the page is open; filter and CSV export.

**Safety.** Dry run per rule (the board only logs what it would do) and one
switch per board that pauses all its rules.

### Files

| File | Where | What |
| --- | --- | --- |
| `sensorboard-logic.json` | `smarthome/` in the home folder | the rules of all rooms |
| `sensorboard-logic-log.json` | same folder | the collected log, last 3000 entries |
| `tuya_devices.json` | same folder | TuyaPulse's devices and local keys; read only |
| `firmwarestore/store.json` | the Firmware Store's folder | the boards' addresses; read only, if it is there |

### Permissions

`files`, `sensors`, `tuya`, `status`. `tuya` is used to list a device's data
points in the editor and makes it an app for admin accounts. Minimum
ShareOS: 0.4.0-beta.5.

## Stages

1. **Firmware, one device.** Tuya 3.3 from the board, rules for its own
   values, the four requests, tested with one real plug or fan on
   `ray-office`. Rules are sent with a small script from the PC.
2. **The app.** The config page above.
3. **More.** Tuya 3.4, the switched state as an MQTT value, finding a device
   again after its address changed, the ESP8266.

## Limits

- A rule uses the values of its own board only.
- Tuya protocol 3.5 (newer devices) is not planned at first.
- Every device needs its local key, as in TuyaPulse.
- A Tuya device should keep its address (a DHCP reservation in the router)
  until stage 3.
- Rules by time alone (on at 07:00) are not part of this; that is a timer.

## Open questions

- Which Tuya devices are there (plug, fan controller, light), which protocol
  version do they report in TuyaPulse, and are their local keys known?
- May the firmware take code from `shareos-tuya.c` (then GPL-2.0-only for
  the firmware, which has no licence file yet), or is the Tuya part written
  fresh from the protocol?
- Is the approval password the right one for rules too, or should rules have
  their own password?
- Should the switched state be published to the broker (the fan as a line in
  SensorBoard)?

## What was checked

Read in the source, not run: the board's web server and identity in
`src/main.cpp` of the sensor firmware; `www-apps/_shareos/app.js`,
`cgi/tuya`, `cgi/sensors`, `parts/rpc/app-services.uc`, `parts/rpc/files.uc`,
`usr/sbin/shareos-apps`, `usr/sbin/shareos-mqtt`, `src/shareos-tuya` of
ShareOS v0.4.0-beta.6; and `apps/tuyapulse/files/app.js`.
