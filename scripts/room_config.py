# Runs before every build: takes the room being built (the PlatformIO
# environment name) and hands its settings to the firmware as defines: the
# credentials from secrets.ini, the sensor type from platformio.ini
# (custom_sensor) and the firmware version from git. Each board therefore only carries its own MQTT password.
#
# An environment named type-<type> (type-esp32s3-dht11) is a firmware for the
# Firmware Store app on the NAS: it gets no room and no credentials. A board
# that once ran a room build keeps those in its flash and uses them.
import configparser
import os
import re
import sys

Import("env")  # noqa: F821 - provided by PlatformIO

room = env["PIOENV"]
path = os.path.join(env.subst("$PROJECT_DIR"), "secrets.ini")

# the version the firmware reports: worked out by the tools' own function, so
# the dashboard can compare a board with what this PC would build
sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "tools"))
from common import CHIP_OF_BOARD, SENSOR_NAMES, TYPE_PREFIX, firmware_version, type_id  # noqa: E402

is_type = room.startswith(TYPE_PREFIX)


def fail(message):
    sys.stderr.write("\n*** %s\n\n" % message)
    env.Exit(1)


if not is_type and not os.path.isfile(path):
    fail("secrets.ini is missing: copy secrets.example.ini to secrets.ini and fill it in.")

cfg = configparser.ConfigParser(interpolation=None)
if not is_type:
    cfg.read(path, encoding="utf-8")


def get(section, key):
    value = cfg.get(section, key, fallback="").strip()
    if not value:
        fail("secrets.ini: [%s] %s is empty." % (section, key))
    return value


# the same rule the NAS applies to device names
if not re.match(r"^[a-z][a-z0-9_-]{0,31}$", room):
    fail('Room name "%s" is not valid: small letters a-z, digits, - and _ only.' % room)

password = cfg.get("rooms", room, fallback="").strip()
if not is_type and not password:
    fail(
        'No MQTT password for room "%s". Add the device "%s" on the NAS '
        "(Services > MQTT > Add device) and put its password in secrets.ini "
        "under [rooms]." % (room, room)
    )

# custom_sensor in platformio.ini -> define for the firmware.
# SENSOR_DHT_TYPE is the type constant of the DHT library; the I2C module gets
# a define of its own. The name the firmware prints and reports is in
# SENSOR_NAMES (tools/common.py), which the tools compare against.
SENSORS = {
    "am2302": ("SENSOR_DHT_TYPE", "DHT22"),
    "dht22": ("SENSOR_DHT_TYPE", "DHT22"),
    "dht11": ("SENSOR_DHT_TYPE", "DHT11"),
    "aht20_bmp280": ("SENSOR_AHT20_BMP280", 1),
}
sensor = env.GetProjectOption("custom_sensor", "am2302").strip().lower()
if sensor not in SENSORS:
    fail(
        'Room "%s": custom_sensor = %s is not known. Use one of: %s.'
        % (room, sensor, ", ".join(sorted(SENSORS)))
    )
sensor_define, sensor_name = SENSORS[sensor], SENSOR_NAMES[sensor]

# The firmware type: what one firmware file fits (chip and sensor). A board
# refuses a firmware from the store that is for another chip.
fw_type = type_id(CHIP_OF_BOARD.get(env.GetProjectOption("board", "")), sensor)
if not fw_type:
    fail('Room "%s": board = %s is not in CHIP_OF_BOARD (tools/common.py).' % (room, env.GetProjectOption("board", "")))
if is_type and room != TYPE_PREFIX + fw_type:
    fail(
        "[env:%s] builds the type %s: name it [env:%s%s], or correct its board / custom_sensor."
        % (room, fw_type, TYPE_PREFIX, fw_type)
    )

# Upload over WiFi: "--upload-port <IP address>" makes PlatformIO use espota.
# It then needs the board's update password, which is the room's MQTT password.
upload_port = env.subst("$UPLOAD_PORT")
over_wifi = bool(upload_port) and not re.match(r"^(COM\d+|/dev/)", upload_port, re.I)
if over_wifi and is_type:
    fail(
        "A type build has no password for an update from the PC. Send a room "
        "build (python tools/ota.py <room>), or put this file into the Firmware Store."
    )
if over_wifi:
    env.Append(UPLOAD_FLAGS=["--auth=" + password])

env.Append(
    CPPDEFINES=[
        sensor_define,
        ("SENSOR_NAME", env.StringifyMacro(sensor_name)),
        ("FW_TYPE", env.StringifyMacro(fw_type)),
        ("FW_VERSION", env.StringifyMacro(firmware_version(env.subst("$PROJECT_DIR")))),
    ]
)
if not is_type:
    # The approval password of the Firmware Store ([store] key): the board keeps
    # it and takes a firmware from the store only with a signature made with it.
    # Without one the store cannot update the board.
    store_key = cfg.get("store", "key", fallback="").strip()
    if len(store_key) > 64:
        fail("secrets.ini: [store] key is longer than 64 characters.")
    if not store_key:
        print('Note: secrets.ini has no [store] key, so the Firmware Store cannot update "%s".' % room)
    env.Append(
        CPPDEFINES=[
            ("DEVICE_NAME", env.StringifyMacro(room)),
            ("WIFI_SSID", env.StringifyMacro(get("wifi", "ssid"))),
            ("WIFI_PASSWORD", env.StringifyMacro(get("wifi", "password"))),
            ("MQTT_HOST", env.StringifyMacro(get("mqtt", "host"))),
            ("MQTT_PORT", int(get("mqtt", "port"))),
            ("MQTT_PASSWORD", env.StringifyMacro(password)),
            ("STORE_KEY", env.StringifyMacro(store_key)),
        ]
    )
