"""Shared by the tools in this folder: project settings and a small MQTT client.

Only the Python standard library is used, so nothing has to be installed.
"""
import configparser
import re
import select
import socket
import struct
import subprocess
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class SettingsError(Exception):
    pass


# [env:type-<type>] in platformio.ini: a firmware for the Firmware Store, with
# no room inside. Every other [env:<name>] is a room.
TYPE_PREFIX = "type-"


def env_names():
    """Every [env:<name>] of platformio.ini, in its order."""
    text = (ROOT / "platformio.ini").read_text(encoding="utf-8")
    return re.findall(r"^\[env:([a-z][a-z0-9_-]*)\]", text, re.M)


def room_order():
    """The rooms in the order of platformio.ini ([env:<room>] lines)."""
    return [n for n in env_names() if not n.startswith(TYPE_PREFIX)]


def type_order():
    """The firmware types platformio.ini can build for the store, e.g. "esp32s3-dht11"."""
    return [n[len(TYPE_PREFIX):] for n in env_names() if n.startswith(TYPE_PREFIX)]


def load_settings():
    """Broker address and the rooms that have a password in secrets.ini.

    Returns (host, port, {room: password}) with the rooms in platformio.ini order.
    """
    path = ROOT / "secrets.ini"
    if not path.is_file():
        raise SettingsError("secrets.ini is missing: copy secrets.example.ini to secrets.ini and fill it in.")
    cfg = configparser.ConfigParser(interpolation=None)
    cfg.read(path, encoding="utf-8")
    host = cfg.get("mqtt", "host", fallback="").strip()
    if not host:
        raise SettingsError("secrets.ini: [mqtt] host is empty.")
    port = int(cfg.get("mqtt", "port", fallback="1883"))
    passwords = dict(cfg.items("rooms")) if cfg.has_section("rooms") else {}
    names = room_order() + [n for n in passwords if n not in room_order()]
    rooms = {n: passwords[n].strip() for n in names if passwords.get(n, "").strip()}
    return host, port, rooms


def load_nas():
    """The NAS account for reading the stored history, from secrets.ini [nas].

    Returns {"url", "apps_url", "user", "password"}, or None when no account is given.
    """
    cfg = configparser.ConfigParser(interpolation=None)
    cfg.read(ROOT / "secrets.ini", encoding="utf-8")
    user = cfg.get("nas", "user", fallback="").strip()
    password = cfg.get("nas", "password", fallback="").strip()
    if not user or not password:
        return None
    host = cfg.get("mqtt", "host", fallback="").strip()
    return {
        "url": cfg.get("nas", "url", fallback="").strip() or "http://" + host,
        "apps_url": cfg.get("nas", "apps_url", fallback="").strip() or "http://%s:8081" % host,
        "user": user,
        "password": password,
    }


# custom_sensor in platformio.ini -> the name the firmware prints and reports
SENSOR_NAMES = {"am2302": "AM2302", "dht22": "DHT22", "dht11": "DHT11", "aht20_bmp280": "AHT20+BMP280"}

# board in platformio.ini -> the chip name the firmware reports (CHIP_NAME in main.cpp)
CHIP_OF_BOARD = {
    "esp32-s3-devkitc-1": "ESP32-S3",
    "esp32-c3-devkitm-1": "ESP32-C3",
    "esp32dev": "ESP32",
    "nodemcuv2": "ESP8266",
}


def type_id(chip, sensor):
    """The firmware type of a chip name and a custom_sensor value: "esp32s3-dht11".

    A type is what one firmware file fits: the chip and the sensor. dht22 and
    am2302 are the same sensor and share a type. None when either is unknown.
    """
    sensor = (sensor or "").lower()
    if not chip or sensor not in SENSOR_NAMES:
        return None
    sensor = "am2302" if sensor == "dht22" else sensor
    return chip.lower().replace("-", "") + "-" + sensor.replace("_", "-")


def room_build(room):
    """What platformio.ini builds for a room (or another [env:<name>]):
    {"board": chip name, "sensor_type": sensor name, "type": firmware type}.

    A value is None when platformio.ini names something this table does not know.
    """
    cfg = configparser.ConfigParser(interpolation=None, strict=False)
    cfg.read(ROOT / "platformio.ini", encoding="utf-8")

    def option(name):
        section, seen = "env:" + room, set()
        while section and section not in seen and cfg.has_section(section):
            seen.add(section)
            if cfg.has_option(section, name):
                return cfg.get(section, name).split(";")[0].strip()
            section = cfg.get(section, "extends", fallback="").split(";")[0].strip()
        return cfg.get("env", name, fallback="").split(";")[0].strip()

    sensor = (option("custom_sensor") or "am2302").lower()
    chip = CHIP_OF_BOARD.get(option("board"))
    return {"board": chip, "sensor_type": SENSOR_NAMES.get(sensor), "type": type_id(chip, sensor)}


def build_mismatch(reported, room):
    """Compares what a board says it is with what would be built for its room.

    reported: the board's retained values (or the dashboard's info for it).
    Returns (chip, sensor): each None when it fits or cannot be compared, else
    (what the board has, what the firmware is built for).
    """
    want = room_build(room)

    def differs(key):
        have = reported.get(key)
        return (have, want[key]) if have and want[key] and have != want[key] else None

    return differs("board"), differs("sensor_type")


# what goes into a firmware: a change anywhere else leaves the version alone
FIRMWARE_PATHS = ["src", "scripts", "platformio.ini"]


def firmware_version(root=ROOT):
    """The version a firmware built now carries, from git.

    "v1.0.0" when the last commit that changed the firmware has that tag,
    "v1.0.0-2-g1a2b3c4" two firmware commits later, and a "+" at the end when
    firmware files have changes that are not committed. "dev" without git.
    The build script (scripts/room_config.py) and the tools both use this, so
    a board's version can be compared with what this PC would build.
    """
    def git(*args):
        r = subprocess.run(["git", "-C", str(root)] + list(args), capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=20)
        if r.returncode != 0:
            raise OSError(r.stderr.strip())
        return r.stdout.strip()

    try:
        commit = git("log", "-1", "--format=%H", "--", *FIRMWARE_PATHS)
        if not commit:
            return "dev"
        version = git("describe", "--tags", "--match", "v[0-9]*", "--always", "--abbrev=7", commit)
        if git("status", "--porcelain", "--", *FIRMWARE_PATHS):
            version += "+"
        return version
    except (OSError, subprocess.SubprocessError):
        return "dev"


class MqttError(Exception):
    pass


REFUSED = {
    1: "protocol version not accepted",
    2: "client id rejected",
    3: "broker unavailable",
    4: "wrong user name or password",
    5: "not authorized",
}


def _text(s):
    data = s.encode("utf-8")
    return struct.pack(">H", len(data)) + data


class MiniMqtt:
    """Just enough MQTT 3.1.1 to sign in, subscribe and receive messages.

    A room's own user name and password may read everything below
    sensors/<room>/, so the tools sign in as the room. The client id differs
    from the board's, so the board is not pushed off the broker.
    """

    def __init__(self, host, port, user, password, keepalive=60):
        self.host, self.port, self.user, self.password = host, port, user, password
        self.keepalive = keepalive
        self.sock = None

    def connect(self, timeout=5):
        self.sock = socket.create_connection((self.host, self.port), timeout)
        self.sock.settimeout(10)
        client_id = "pc-%s-%s" % (self.user, uuid.uuid4().hex[:8])
        header = _text("MQTT") + bytes([4, 0xC2]) + struct.pack(">H", self.keepalive)
        self._send(0x10, header + _text(client_id) + _text(self.user) + _text(self.password))
        kind, _, body = self._read_packet()
        if kind != 2 or len(body) < 2:
            raise MqttError("unexpected answer from the broker")
        if body[1] != 0:
            raise MqttError(REFUSED.get(body[1], "refused (code %d)" % body[1]))

    def subscribe(self, topic):
        self._send(0x82, struct.pack(">H", 1) + _text(topic) + b"\x00")

    def listen(self, on_message, seconds=None, stop=None):
        """Calls on_message(topic, payload_text, retained) for every message.

        Returns after `seconds`, or when stop() is true, or when on_message
        returns True. Raises MqttError / OSError when the connection is lost.
        """
        end = None if seconds is None else time.monotonic() + seconds
        last_ping = time.monotonic()
        while True:
            now = time.monotonic()
            if end is not None and now >= end:
                return
            if stop is not None and stop():
                return
            if now - last_ping >= self.keepalive / 2:
                self._send(0xC0, b"")
                last_ping = now
            ready, _, _ = select.select([self.sock], [], [], 0.5)
            if not ready:
                continue
            kind, flags, body = self._read_packet()
            if kind != 3:           # only PUBLISH matters here
                continue
            (n,) = struct.unpack(">H", body[:2])
            topic = body[2:2 + n].decode("utf-8", "replace")
            rest = body[2 + n:]
            if (flags >> 1) & 3:    # QoS > 0 carries a packet id
                rest = rest[2:]
            if on_message(topic, rest.decode("utf-8", "replace"), bool(flags & 1)):
                return

    def close(self):
        if self.sock:
            try:
                self.sock.sendall(b"\xe0\x00")   # DISCONNECT
            except OSError:
                pass
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def _send(self, head, body):
        n, length = len(body), b""
        while True:
            byte, n = n % 128, n // 128
            length += bytes([byte | (0x80 if n else 0)])
            if not n:
                break
        self.sock.sendall(bytes([head]) + length + body)

    def _read_exact(self, n):
        data = b""
        while len(data) < n:
            chunk = self.sock.recv(n - len(data))
            if not chunk:
                raise MqttError("the broker closed the connection")
            data += chunk
        return data

    def _read_packet(self):
        first = self._read_exact(1)[0]
        length, shift = 0, 0
        while True:
            byte = self._read_exact(1)[0]
            length |= (byte & 0x7F) << shift
            if not byte & 0x80:
                break
            shift += 7
        return first >> 4, first & 0x0F, self._read_exact(length)


def read_room(host, port, room, password, seconds=1.5):
    """The retained values of one room: {"status": "online", "ip": ..., "temperature": "23.1", ...}."""
    values = {}
    prefix = "sensors/%s/" % room

    def got(topic, payload, retained):
        if topic.startswith(prefix):
            values[topic[len(prefix):]] = payload

    client = MiniMqtt(host, port, room, password)
    client.connect()
    try:
        client.subscribe(prefix + "#")
        client.listen(got, seconds=seconds)
    finally:
        client.close()
    return values
