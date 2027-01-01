# SensorBoard Firmware Store

Keeps the firmware of the ESP32 / ESP8266 room sensors whose values SensorBoard
shows ([ESP32_Sensor_ShareOS](https://github.com/Rambooka/ESP32_Sensor_ShareOS)),
and sends it to the sensors: upload, approve, update, with a history of every
step.

- **Sensors** – one row per room. The list fills itself: every room that sends
  values to the MQTT broker of the box is in it, and the app looks up its board
  in the home network. Each row shows the firmware type, the version the board
  runs, the latest approved version, a state (up to date, behind, ahead of the
  store, not reachable …) and an **Update** button. *Details* has the address,
  WiFi signal, running time, the last steps, a button that blinks the board's
  LED and a way to install any approved version by hand.
- **Firmware** – one row per firmware type, that is chip and sensor
  (`esp32s3-dht11`, `esp32s3-am2302`, `esp32c3-aht20-bmp280` …): the approved
  version, versions waiting, how many sensors are up to date, the release notes
  and **Update N sensors**. *Versions* lists every file of the type with
  Approve, Reject, Withdraw, Notes, Download and Delete.
- **Wiring** – every type has a picture of how its sensor is wired to its
  board, in the breadboard style, with a table of the wires.
- **Approval** – an uploaded file waits. Approving asks for the approval
  password and signs the file; the password itself is not stored. Every sensor
  holds the same password and checks the signature and the SHA-256 of the file
  itself, so a sensor takes no file that was not approved, and none that was
  changed afterwards. Sending an approved file needs no password.
- **History** – who uploaded, approved, rejected, withdrew or deleted what and
  when, and every update of a sensor with the version before and the result.
  Filter by sensor or type, CSV export.

The store is the folder `firmwarestore` on the box: `store.json`,
`history.json` and the files under `firmware/`. It starts in your personal
folder; ⚙ moves it to a folder that other accounts reach too.

## What it needs

- ShareOS 0.4.0-beta.5 with *Services → MQTT* switched on and "Keep the values
  of the sensors" (permission `sensors`), and the permissions `files` (the
  store folder) and `status` (the chip "N sensors behind" in the header).
- Sensors with firmware **v1.4.0 or newer**. Older boards send values but do
  not answer the store: update them from the PC once (`python tools/ota.py
  <room>`), with `[store] key` set in `secrets.ini`.
- Firmware files made with `python tools/release.py` on the PC
  (`dist/firmware/sensorfw-<type>-<version>.bin`). The app reads type and
  version from the file itself and refuses room builds, which carry a room's
  passwords.
- **ShareOS opened with `http://` from a browser in the home network.** A web
  app has no program of its own on the box, so the browser carries the file
  from the box to the sensor. Over HTTPS a browser does not let a page talk to
  the sensors, which only speak HTTP; from outside the home network they are
  not reachable at all.

## Limits

- The approval password protects what runs on the sensors, not the store's
  bookkeeping: whoever can write the store folder can change notes, states and
  the history, but cannot make a sensor take an unapproved file.
- A file approved once stays valid for the sensors: "Withdraw" only stops the
  store from offering it. Changing the approval password on the sensors ends
  all old approvals.
- The search for boards asks every address of the network (`x.x.x.1` to
  `.254`) for `/info`. The network is taken from the address of the box or
  set under ⚙.
- English only.
