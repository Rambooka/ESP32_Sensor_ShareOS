# Runs before every build: takes the room being built (the PlatformIO
# environment name) and hands its settings to the firmware as defines: the
# credentials from secrets.ini and the sensor type from platformio.ini
# (custom_sensor). Each board therefore only carries its own MQTT password.
import configparser
import os
import re
import sys

Import("env")  # noqa: F821 - provided by PlatformIO

room = env["PIOENV"]
path = os.path.join(env.subst("$PROJECT_DIR"), "secrets.ini")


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

# custom_sensor in platformio.ini -> the type constant of the DHT library
SENSORS = {
    "am2302": ("DHT22", "AM2302"),
    "dht22": ("DHT22", "DHT22"),
    "dht11": ("DHT11", "DHT11"),
}
sensor = env.GetProjectOption("custom_sensor", "am2302").strip().lower()
if sensor not in SENSORS:
    fail(
        'Room "%s": custom_sensor = %s is not known. Use one of: %s.'
        % (room, sensor, ", ".join(sorted(SENSORS)))
    )
sensor_type, sensor_name = SENSORS[sensor]

env.Append(
    CPPDEFINES=[
        ("SENSOR_TYPE", sensor_type),
        ("SENSOR_NAME", env.StringifyMacro(sensor_name)),
        ("DEVICE_NAME", env.StringifyMacro(room)),
        ("WIFI_SSID", env.StringifyMacro(get("wifi", "ssid"))),
        ("WIFI_PASSWORD", env.StringifyMacro(get("wifi", "password"))),
        ("MQTT_HOST", env.StringifyMacro(get("mqtt", "host"))),
        ("MQTT_PORT", int(get("mqtt", "port"))),
        ("MQTT_PASSWORD", env.StringifyMacro(password)),
    ]
)
