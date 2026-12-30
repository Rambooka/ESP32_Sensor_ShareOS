# Runs before every build: takes the room being built (the PlatformIO
# environment name) and hands its settings to the firmware as defines: the
# credentials from secrets.ini, the sensor type from platformio.ini
# (custom_sensor) and the firmware version from git. Each board therefore only carries its own MQTT password.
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
from common import SENSOR_NAMES, firmware_version  # noqa: E402


def fail(message):
    sys.stderr.write("\n*** %s\n\n" % message)
    env.Exit(1)


if not os.path.isfile(path):
    fail("secrets.ini is missing: copy secrets.example.ini to secrets.ini and fill it in.")

cfg = configparser.ConfigParser(interpolation=None)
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
if not password:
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

# Upload over WiFi: "--upload-port <IP address>" makes PlatformIO use espota.
# It then needs the board's update password, which is the room's MQTT password.
upload_port = env.subst("$UPLOAD_PORT")
if upload_port and not re.match(r"^(COM\d+|/dev/)", upload_port, re.I):
    env.Append(UPLOAD_FLAGS=["--auth=" + password])

env.Append(
    CPPDEFINES=[
        sensor_define,
        ("SENSOR_NAME", env.StringifyMacro(sensor_name)),
        ("DEVICE_NAME", env.StringifyMacro(room)),
        ("FW_VERSION", env.StringifyMacro(firmware_version(env.subst("$PROJECT_DIR")))),
        ("WIFI_SSID", env.StringifyMacro(get("wifi", "ssid"))),
        ("WIFI_PASSWORD", env.StringifyMacro(get("wifi", "password"))),
        ("MQTT_HOST", env.StringifyMacro(get("mqtt", "host"))),
        ("MQTT_PORT", int(get("mqtt", "port"))),
        ("MQTT_PASSWORD", env.StringifyMacro(password)),
    ]
)
