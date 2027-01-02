# SensorBoard Logic

Rules that let a room sensor switch a Tuya device: *when the temperature of
hannah-bedroom goes above 26 °C, switch the fan on; when it is back below
20 °C, switch it off; only between 17:00 and 05:00.* The sensors are the ESP32
boards of [ESP32_Sensor_ShareOS](https://github.com/Rambooka/ESP32_Sensor_ShareOS),
whose values SensorBoard shows.

**The rules run on the sensor board**, from the board's own values, and the
board talks to the Tuya device itself over the home network. The box and this
app are only needed to set the rules up: once a board has its rules it goes on
switching while the box is off.

- **Rules** – one panel per sensor. A rule has a value (temperature, humidity,
  dew point, air pressure, WiFi signal), a limit it starts at (above or
  below), the value it ends at, optionally how long the value must stay past
  the limit, hours of the day (times, or sunrise / sunset with minutes before
  or after), days of the week, and shortest on and off times. It switches one
  or two Tuya devices on or off at the start and at the end, or sets data
  points you give as JSON. Each rule shows how it stands on the board: waiting, active,
  outside its hours, device not reached.
- **Send to board** – changes are saved on the box first; *Send to board* puts
  the rules of a sensor on its board. It asks for the approval password (the
  one of the Firmware Store) once per visit.
- **Try** – has the board do the start or the end of a rule now, to see that
  it reaches the device.
- **Hold** – keeps a rule's devices on or off for 15 minutes to 24 hours,
  whatever the value is. Afterwards the rule decides again and switches if it
  has to. The board keeps a hold in its memory only: a restart ends it.
- **Timeline** – the values of a sensor over 24 hours or 7 days with the
  limits of its rules and the times each rule was active. Those times come
  from the log, so a time the app was closed for long may be missing.
- **Dry run** and **Pause** – a rule in dry run, or a paused sensor, only
  writes into the log what it would have switched.
- **Devices** – the Tuya devices of the TuyaPulse app (its list in your
  personal folder), plus devices added here by hand. *Read state* shows a
  device's data points.
- **Log** – what the boards did: rule started, rule ended, device switched,
  failed. A board keeps its last 32 events until it restarts; the app collects
  them whenever it is open.

## How a rule behaves

- A board checks its rules every 30 seconds against the mean of its last 30
  seconds of readings, the same values it sends to the box.
- A rule starts when the value is past the limit (for as long as asked) inside
  its hours. It ends when the value is back past the second value, **or when
  its hours are over**. At the start and at the end the board sets the device;
  in between it leaves the device alone, so switching it by hand is not undone.
- A device that is already as wanted is left as it is. A device that does not
  answer is tried again at every check.
- A rule that is deleted or switched off while it is active is ended by the
  board when the new rules arrive: it does its end action once.
- After a restart a board knows which rules were active and carries on.
- Rules with hours need the time: the board takes it from the internet (NTP)
  and the app sends the time zone of your browser, daylight saving included.

## What it needs

- ShareOS 0.4.0-beta.5 with *Services → MQTT* switched on and "Keep the values
  of the sensors". Permissions: `files` (the rules in your personal folder,
  the list of the TuyaPulse app), `sensors` (which sensors there are), `tuya`
  (*Read state*), `status`.
- Sensor boards with an ESP32 and firmware **v1.5.0 or newer**; days of the
  week, sunrise / sunset and *Hold* need **v1.6.0**. ESP8266 boards cannot
  run rules.
- For sunrise and sunset: the place of the house (latitude and longitude) in
  the settings. It is sent to the boards, nowhere else.
- Tuya devices with the local protocol 3.3 or 3.4 and a fixed address in the
  home network. The board needs a device's address, id and local key; the app
  takes them from TuyaPulse.
- **A browser in the home network and ShareOS opened with `http://`.** A web
  app has no program of its own on the box, so the browser sends the rules to
  the board. Over HTTPS a browser does not let a page talk to the boards.

## Where things are kept

In the folder `smarthome` of your personal folder on the box:

| File | What |
| --- | --- |
| `sensorboard-logic.json` | the rules per sensor, the address of each board, devices added by hand |
| `sensorboard-logic-log.json` | what the boards reported, newest last (2000 entries) |
| `tuya_devices.json` | the TuyaPulse app's devices; read, never written |

## How rules reach a board

A board takes rules only when they are signed with a key made from the
approval password, and they travel encrypted, because they carry the local
keys of the Tuya devices:

- sign key: hex text of HMAC-SHA256(password, `sensorfw-rules-mac`)
- crypt key: first 16 bytes of HMAC-SHA256(password, `sensorfw-rules-enc`)
- body of `POST /rules?serial=<n>&sig=<hex>`: hex of 16 random bytes and
  AES-128-CTR(rules text) with those bytes as the first counter
- sig: HMAC-SHA256(sign key, `rules\n<room>\n<serial>\n` + body)

The serial rises with every send and the board refuses one it has seen, so an
old set cannot be sent again. The board never gives a local key back:
`GET /rules` lists the devices without their keys.

On the board the rules and the keys of their devices are stored in its flash
as plain text. Anyone who holds the board can read them out, as with its WiFi
password.

## Limits

- 8 rules and 8 devices per board, one device per rule.
- A board talks to a device for up to a few seconds; during that time it does
  nothing else. A device that stays unreachable costs about 2 seconds every
  30 seconds.
- The log in the app has gaps when the app was not open for long: a board
  keeps 32 events.

`PROPOSAL.md` in this folder is the design this was built from;
`SHAREOS-REQUEST.md` is a request to ShareOS that is not needed for it.
