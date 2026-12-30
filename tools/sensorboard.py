"""A dashboard on this PC for the room sensors: current values and graphs.

    python tools/sensorboard.py             start it and open the browser
    python tools/sensorboard.py --port 8900 --no-browser

It reads along at the MQTT broker (signed in as each room from secrets.ini),
keeps what it sees in tools/data/sensorboard.db and serves a page on
http://localhost:8765. Graphs for day, week, month and year, with one graph per
kind of value and every room in it. The page also has a Firmware section that
sends new firmware to rooms over WiFi (what tools/ota.py does).

The history is only what this tool recorded itself: it starts empty and has
gaps for the times the tool was not running. The NAS keeps the full history;
its own SensorBoard app shows that.
"""
import argparse
import csv
import io
import json
import socket
import sqlite3
import sys
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import ota
from common import MiniMqtt, MqttError, SettingsError, load_settings

HERE = Path(__file__).resolve().parent
DATA = HERE / "data"
PAGE = HERE / "sensorboard.html"

MIN_GAP = 30          # seconds between two stored points of a series, as on the NAS

# range -> (seconds shown, seconds per point in the graph)
RANGES = {
    "day": (86400, 300),
    "week": (7 * 86400, 1800),
    "month": (31 * 86400, 2 * 3600),
    "year": (366 * 86400, 86400),
}


class Store:
    """The latest values in memory, the history in SQLite."""

    def __init__(self, rooms):
        DATA.mkdir(exist_ok=True)
        self.lock = threading.Lock()
        self.db = sqlite3.connect(str(DATA / "sensorboard.db"), check_same_thread=False)
        self.db.execute("CREATE TABLE IF NOT EXISTS points (t INTEGER, device TEXT, name TEXT, value REAL)")
        self.db.execute("CREATE INDEX IF NOT EXISTS points_series ON points (device, name, t)")
        self.db.commit()
        self.rooms = list(rooms)
        self.latest = {r: {} for r in rooms}      # room -> name -> [value, time]
        self.info = {r: {"status": None, "ip": None, "link": "connecting"} for r in rooms}
        self.stored = {}                           # (room, name) -> time of the last stored point

    def link(self, room, text):
        with self.lock:
            self.info[room]["link"] = text

    def message(self, room, name, payload, retained):
        now = int(time.time())
        with self.lock:
            if name in ("status", "ip"):
                self.info[room][name] = payload
                return
            try:
                value = float(payload)
            except ValueError:
                return
            if value != value or abs(value) > 1e12:   # NaN, nonsense
                return
            # a retained value is the last one sent, maybe long ago: show it,
            # but do not record it as measured now
            self.latest[room][name] = [value, None if retained else now]
            if retained or now - self.stored.get((room, name), 0) < MIN_GAP:
                return
            self.stored[(room, name)] = now
            self.db.execute("INSERT INTO points VALUES (?, ?, ?, ?)", (now, room, name, value))
            self.db.commit()

    def state(self):
        with self.lock:
            return {
                "now": int(time.time()),
                "rooms": [{"name": r, **self.info[r], "values": self.latest[r]} for r in self.rooms],
            }

    def history(self, rng, end):
        span, step = RANGES[rng]
        start = end - span
        with self.lock:
            rows = self.db.execute(
                "SELECT name, device, (t / ?) * ? AS bucket, AVG(value), MIN(value), MAX(value) "
                "FROM points WHERE t >= ? AND t < ? GROUP BY name, device, bucket ORDER BY bucket",
                (step, step, start, end)).fetchall()
        series = {}
        for name, device, bucket, avg, low, high in rows:
            series.setdefault(name, {}).setdefault(device, []).append(
                [bucket, round(avg, 2), round(low, 2), round(high, 2)])
        return {"from": start, "to": end, "step": step, "rooms": self.rooms, "series": series}

    def export(self, rng, end):
        span, _ = RANGES[rng]
        with self.lock:
            rows = self.db.execute(
                "SELECT t, device, name, value FROM points WHERE t >= ? AND t < ? ORDER BY t",
                (end - span, end)).fetchall()
        out = io.StringIO()
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(["time", "room", "name", "value"])
        for t, device, name, value in rows:
            writer.writerow([time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(t)), device, name, value])
        return out.getvalue()


class Updater:
    """Firmware updates started from the page: one run at a time, in the background."""

    def __init__(self, host, port, rooms):
        self.host, self.port, self.rooms = host, port, rooms
        self.lock = threading.Lock()
        self.running = False
        self.log = []
        self.results = {}

    def state(self):
        with self.lock:
            return {"running": self.running, "log": list(self.log), "results": dict(self.results)}

    def start(self, names):
        """None if the run started, otherwise why not."""
        names = [n for n in names if n in self.rooms]
        if not names:
            return "no known room given"
        pio = ota.find_pio()
        if not pio:
            return "PlatformIO (pio) was not found on this PC"
        with self.lock:
            if self.running:
                return "an update is already running"
            self.running, self.log, self.results = True, [], {}
        threading.Thread(target=self._run, args=(pio, names), daemon=True).start()
        return None

    def _say(self, text):
        with self.lock:
            self.log.append(text)

    def _run(self, pio, names):
        try:
            for name in names:
                try:
                    ok = ota.update_room(pio, self.host, self.port, name, self.rooms[name], say=self._say)
                except Exception as e:          # keep going with the other rooms
                    self._say("    FAILED: %s" % e)
                    ok = False
                with self.lock:
                    self.results[name] = ok
        finally:
            with self.lock:
                self.running = False


def follow_room(store, host, port, room, password, stopping):
    """Reads along as one room; signs in again whenever the connection is lost."""
    prefix = "sensors/%s/" % room

    def got(topic, payload, retained):
        if topic.startswith(prefix):
            store.message(room, topic[len(prefix):], payload, retained)

    while not stopping.is_set():
        client = MiniMqtt(host, port, room, password)
        try:
            client.connect()
            client.subscribe(prefix + "#")
            store.link(room, "ok")
            client.listen(got, stop=stopping.is_set)
        except MqttError as e:
            store.link(room, "broker: %s" % e)
        except OSError:
            store.link(room, "broker not reachable")
        finally:
            client.close()
        stopping.wait(10)


def make_handler(store, updater, port):
    # A page of another site, open in the same browser, must not be able to
    # start an update: only requests from this page itself are taken.
    own = ("http://localhost:%d" % port, "http://127.0.0.1:%d" % port)

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            if (urlparse(self.path).path != "/api/ota" or self.headers.get("Origin") not in own
                    or self.headers.get("X-Sensorboard") != "1"):
                self.send_error(403)
                return
            try:
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0")) or 0) or b"{}")
                names = [str(n) for n in body.get("rooms", [])]
            except (ValueError, AttributeError):
                self.send_error(400)
                return
            self.reply(json.dumps({"error": updater.start(names)}), "application/json")

        def reply(self, body, kind, extra=None):
            data = body if isinstance(body, bytes) else body.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            for k, v in (extra or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            url = urlparse(self.path)
            q = parse_qs(url.query)
            rng = q.get("range", ["day"])[0]
            if rng not in RANGES:
                rng = "day"
            try:
                end = int(q.get("end", [0])[0]) or int(time.time()) + 1
            except ValueError:
                end = int(time.time()) + 1
            if url.path == "/":
                self.reply(PAGE.read_bytes(), "text/html; charset=utf-8")
            elif url.path == "/api/state":
                self.reply(json.dumps(store.state()), "application/json")
            elif url.path == "/api/ota":
                self.reply(json.dumps(updater.state()), "application/json")
            elif url.path == "/api/history":
                self.reply(json.dumps(store.history(rng, end)), "application/json")
            elif url.path == "/api/export.csv":
                self.reply(store.export(rng, end), "text/csv; charset=utf-8",
                           {"Content-Disposition": 'attachment; filename="sensors-%s.csv"' % rng})
            else:
                self.send_error(404)

    return Handler


def main():
    parser = argparse.ArgumentParser(description="Dashboard for the room sensors.")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--no-browser", action="store_true", help="do not open the browser")
    args = parser.parse_args()

    try:
        host, port, rooms = load_settings()
    except SettingsError as e:
        sys.exit(str(e))
    if not rooms:
        sys.exit("secrets.ini has no room with a password under [rooms].")

    address = "http://localhost:%d" % args.port
    # Already running (started twice)? Then just show it. Asked by connecting:
    # on Windows a second program can open the same port without an error.
    try:
        socket.create_connection(("127.0.0.1", args.port), 0.5).close()
        print("The dashboard is already running at %s" % address)
        if not args.no_browser:
            webbrowser.open(address)
        return
    except OSError:
        pass

    store = Store(rooms)
    stopping = threading.Event()
    for room, password in rooms.items():
        threading.Thread(target=follow_room, args=(store, host, port, room, password, stopping),
                         daemon=True).start()

    # this PC only: the page has no sign-in
    updater = Updater(host, port, rooms)
    server = ThreadingHTTPServer(("127.0.0.1", args.port), make_handler(store, updater, args.port))
    print("Sensor dashboard on %s  (Ctrl+C stops it)" % address)
    print("Reading %d rooms from the broker at %s:%d" % (len(rooms), host, port))
    if not args.no_browser:
        webbrowser.open(address)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        stopping.set()
        server.server_close()


if __name__ == "__main__":
    main()
