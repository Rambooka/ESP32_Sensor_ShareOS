# ESP32 room sensors for ShareOS

Temperature and humidity sensors for several rooms, built from one code base.
Each board is an ESP32-S3 dev kit with an AM2302 (DHT22) sensor. It joins WiFi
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

- ESP32-S3-N16R8 dev kit (DevKitC-1 style, two USB-C sockets marked COM and USB)
- AM2302 / DHT22 sensor

### Sensor wiring

| AM2302 pin | Wire to ESP32-S3 pin | Purpose |
| --- | --- | --- |
| 1 VCC | 3V3 | Sensor power (3.3 V) |
| 2 DATA | GPIO 4 (marked `4`) | Single-wire data, read every 2 s |
| 3 | not connected | Unused on the AM2302 |
| 4 GND | GND | Ground |

### Pins the firmware uses

| ESP32-S3 pin | Used for | Notes |
| --- | --- | --- |
| 3V3 | Power to the sensor | |
| GND | Ground to the sensor | |
| GPIO 4 | AM2302 data | Set by `DHT_PIN` in `src/main.cpp` |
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
     -> published to MQTT
   ```

7. **Check it on the NAS.** On Services > MQTT the device shows "connected" and
   its `temperature` and `humidity` appear under Values.

8. **Label the board** with its room name. The boards look identical and each
   one only works as the room it was flashed for.

After that the board only needs USB power. It reconnects by itself after a power
cut or a WiFi dropout.

## Adding another room

1. Add a line `[env:new-room]` at the bottom of `platformio.ini`.
2. Add `new-room =` under `[rooms]` in `secrets.ini`.
3. Follow the steps for a new board above.

Names may use small letters a–z, digits, `-` and `_`, and must start with a
letter.

## What a board sends

Readings are taken every 2 seconds and printed on serial. Every 30 seconds the
latest one is published as plain retained numbers:

| Topic | Example |
| --- | --- |
| `sensors/<room>/temperature` | `24.6` (°C) |
| `sensors/<room>/humidity` | `60.8` (% RH) |
| `sensors/<room>/status` | `online`, or `offline` once the board drops off |

30 seconds is the finest interval the NAS stores.

## Status LED

The onboard RGB LED shows what the board is doing:

| LED | Meaning |
| --- | --- |
| Red, blinking slowly | No WiFi |
| Yellow, blinking quickly | WiFi connected, MQTT broker not connected |
| Green, steady and dim | Connected to WiFi and the broker |
| Blue flash | A reading was just published (every 30 seconds) |
| Magenta flash | The sensor did not answer |

Settings at the top of `src/main.cpp`:

- `LED_BRIGHTNESS` (0–255) sets how bright the status colours are. `0` switches
  the LED off altogether, which may suit a bedroom.
- `RGB_LED_PIN` is 48 on most of these boards. If the LED stays dark, try 38.
  Some boards also have an open solder jumper marked `RGB` next to the LED that
  must be bridged before the LED works.

## Troubleshooting

| Serial output | Meaning |
| --- | --- |
| `ERROR: no response from AM2302 on GPIO 4` | Sensor wiring, missing pull-up, or wrong pin. A single one now and then is harmless; that reading is skipped. |
| Never prints `WiFi connected` | Wrong WiFi name or password, or a 5 GHz-only network. |
| `MQTT connect failed (state -2)` | Broker not reachable: check it is switched on and saved on the NAS, and the address in `secrets.ini`. |
| `MQTT connect failed (state 4)` or `(state 5)` | Wrong password, or the device name on the NAS does not match the build target. |
| Build stops with `No MQTT password for room ...` | That room has no password in `secrets.ini` yet. |

## Project layout

| File | Purpose |
| --- | --- |
| `platformio.ini` | Board settings shared by all rooms, and one `[env:<room>]` line per room |
| `secrets.ini` | WiFi, broker address and one MQTT password per room (not in git) |
| `secrets.example.ini` | Template for `secrets.ini` |
| `scripts/room_config.py` | Passes the chosen room's settings into the build, so a board only carries its own password |
| `src/main.cpp` | The firmware |
