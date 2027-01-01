"""Send new firmware to room sensors over WiFi.

    python tools/ota.py --list              show every room: online?, IP, WiFi signal
    python tools/ota.py lounge-room         build and send the firmware for one room
    python tools/ota.py room-a room-b       several rooms, one after the other
    python tools/ota.py --all               every room that is online
    python tools/ota.py lounge-room --ip 192.168.1.95    use this address

The board's address is read from the MQTT broker, where each board publishes it
(sensors/<room>/ip). A board must already run firmware with WiFi updates; the
very first flash of a board needs USB.
"""
import argparse
import shutil
import subprocess
import sys
import time
from pathlib import Path

from common import (ROOT, MiniMqtt, MqttError, SettingsError, build_mismatch, firmware_version, load_settings,
                    read_room)


def find_pio():
    found = shutil.which("pio") or shutil.which("platformio")
    if found:
        return found
    for name in ("pio.exe", "pio"):
        for folder in ("Scripts", "bin"):
            path = Path.home() / ".platformio" / "penv" / folder / name
            if path.is_file():
                return str(path)
    return None


def room_state(host, port, room, password):
    """(values, error): what the room published last, or why it could not be read."""
    try:
        return read_room(host, port, room, password), None
    except MqttError as e:
        return {}, "broker: %s" % e
    except OSError as e:
        return {}, "broker not reachable (%s)" % e


def show_list(host, port, rooms):
    print("This PC builds firmware %s" % firmware_version())
    print("%-18s %-9s %-16s %-9s %-10s %-13s %-18s %s"
          % ("ROOM", "STATUS", "IP", "WIFI", "BOARD", "SENSOR", "FIRMWARE", "LAST VALUES"))
    for room, password in rooms.items():
        v, error = room_state(host, port, room, password)
        if error:
            print("%-18s %s" % (room, error))
            continue
        last = "  ".join("%s=%s" % (k, v[k]) for k in ("temperature", "humidity", "pressure") if k in v)
        rssi = v["rssi"] + " dBm" if "rssi" in v else "-"
        print("%-18s %-9s %-16s %-9s %-10s %-13s %-18s %s"
              % (room, v.get("status", "never seen"), v.get("ip", "-"), rssi, v.get("board", "-"),
                 v.get("sensor_type", "-"), v.get("version", "-"), last))


def wait_online(host, port, room, password, seconds=90):
    """True once the board reports "online" again after its restart."""
    client = MiniMqtt(host, port, room, password)
    try:
        client.connect()
        client.subscribe("sensors/%s/#" % room)
        seen = {"online": False}

        def got(topic, payload, retained):
            # Retained messages are from before the update and prove nothing.
            # Anything fresh was sent by the restarted board: its status,
            # address and first values go out as soon as it is connected.
            if not retained and payload != "offline":
                seen["online"] = True
                return True

        client.listen(got, seconds=seconds)
        return seen["online"]
    except (MqttError, OSError):
        return False
    finally:
        client.close()


def upload(pio, room, ip, password, say=print):
    """Builds the room's firmware and sends it. The password never reaches the screen."""
    cmd = [pio, "run", "-d", str(ROOT), "-e", room, "-t", "upload", "--upload-port", ip]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, encoding="utf-8", errors="replace")
    wanted = ("Uploading", "Sending invitation", "Authenticating", "Waiting", "Result",
              "ERROR", "Error", "error:", "***", "SUCCESS", "FAILED", "No response")
    for line in proc.stdout:
        line = line.rstrip().replace(password, "***")
        if "%" in line and "Uploading:" in line:   # the progress bar, hundreds of lines
            continue
        if "[DEBUG]" in line:
            continue
        if any(w in line for w in wanted):
            say("    " + line)
    return proc.wait() == 0


def update_room(pio, host, port, room, password, ip=None, say=print, force=False):
    """Sends the room's firmware over WiFi; True if the board came back online.

    say(text) gets every line of progress: print on the command line, the
    dashboard collects them for its page.

    Before anything is sent, what the board reports about itself is compared
    with what platformio.ini builds for the room: firmware for another chip is
    never sent, firmware for another sensor type only with force.
    """
    say("%s:" % room)
    v, error = room_state(host, port, room, password)
    if error:
        if not ip:
            say("    skipped, %s" % error)
            return False
        v = {}
    chip, sensor = build_mismatch(v, room)
    if chip:
        say("    NOT sent: the board is an %s, but platformio.ini builds %s for an %s." % (chip[0], room, chip[1]))
        say("    Set the right board for this room in platformio.ini (extends = ...).")
        return False
    if sensor and not force:
        say("    NOT sent: the board runs firmware for the %s sensor, platformio.ini builds %s for the %s."
            % (sensor[0], room, sensor[1]))
        say("    If the sensor was changed and this is intended, update with --force (dashboard: confirm")
        say("    the change). Otherwise correct custom_sensor for this room in platformio.ini.")
        return False
    if sensor:
        say("    sensor type changes from %s to %s, as asked" % sensor)
    if v and not v.get("board"):
        say("    note: this board's firmware does not say what it is yet, so chip and sensor were not checked")
    if not ip:
        if v.get("status") != "online":
            say("    skipped, the board is %s" % v.get("status", "not known to the broker yet"))
            return False
        ip = v.get("ip")
        if not ip:
            say("    skipped: the board has not published its IP address. Its firmware is too old for")
            say("    this; flash it once over USB, or give the address with --ip.")
            return False
    say("    building and sending to %s" % ip)
    ok = upload(pio, room, ip, password, say)
    if not ok:
        say("    first try failed, trying once more")
        time.sleep(3)
        ok = upload(pio, room, ip, password, say)
    if not ok:
        say("    FAILED. If it says \"No response from device\", the Windows firewall may be blocking")
        say("    Python; if authentication failed, this address belongs to another room.")
        return False
    say("    sent, waiting for the board to come back")
    if wait_online(host, port, room, password):
        say("    OK, %s is online again" % room)
        return True
    say("    sent, but the board did not report online within 90 s. Check its LED.")
    return False


def main():
    parser = argparse.ArgumentParser(description="Send new firmware to room sensors over WiFi.")
    parser.add_argument("rooms", nargs="*", help="room names, as in platformio.ini")
    parser.add_argument("--all", action="store_true", help="every room that is online")
    parser.add_argument("--list", action="store_true", help="show the rooms and stop")
    parser.add_argument("--ip", help="send to this address (one room only)")
    parser.add_argument("--force", action="store_true",
                        help="send even if the board reports another sensor type than platformio.ini builds")
    args = parser.parse_args()

    try:
        host, port, rooms = load_settings()
    except SettingsError as e:
        sys.exit(str(e))

    if args.list:
        show_list(host, port, rooms)
        return
    names = list(rooms) if args.all else args.rooms
    if not names:
        parser.print_help()
        return
    unknown = [n for n in names if n not in rooms]
    if unknown:
        sys.exit("No password in secrets.ini for: %s" % ", ".join(unknown))
    if args.ip and len(names) != 1:
        sys.exit("--ip works with exactly one room.")

    pio = find_pio()
    if not pio:
        sys.exit("PlatformIO (pio) was not found. Install it, or add it to PATH.")
    results = {n: update_room(pio, host, port, n, rooms[n], args.ip, force=args.force) for n in names}
    if len(results) > 1:
        print()
        for name, ok in results.items():
            print("%-18s %s" % (name, "updated" if ok else "NOT updated"))
    sys.exit(0 if all(results.values()) else 1)


if __name__ == "__main__":
    main()
