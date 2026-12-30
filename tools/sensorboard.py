"""A dashboard on this PC for the room sensors: current values and graphs.

    python tools/sensorboard.py             start it and open the browser
    python tools/sensorboard.py --port 8900 --no-browser

It reads along at the MQTT broker (signed in as each room from secrets.ini),
keeps what it sees in tools/data/sensorboard.db and serves a page on
http://localhost:8765. Graphs for day, week, month and year, with one graph per
kind of value and every room in it. The page also has a Firmware section that
sends new firmware to rooms over WiFi (what tools/ota.py does), alerts
(alerts.py): a room passes a limit set on the page, or a board goes offline,
and a mould risk per room from its last 24 hours of humidity (mould.py).

The graphs show the history the NAS keeps, when secrets.ini has a NAS account
under [nas] (see nas.py). Without one, or while the NAS does not answer, they
show what this tool recorded itself: that starts empty and has gaps for the
times the tool was not running.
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
from alerts import Alerts, SettingsRefused, notify
from common import (MiniMqtt, MqttError, SettingsError, firmware_version, load_nas, load_settings,
                    room_build)
from mould import describe, mould_risk
from nas import NasHistory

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
        self.info = {r: {"status": None, "ip": None, "version": None, "board": None, "sensor_type": None,
                         "link": "connecting"} for r in rooms}
        self.built = (0, "dev", {})                # (when asked, version this PC would build, per room what)
        self.stored = {}                           # (room, name) -> time of the last stored point
        self.heard = {}                            # room -> time of its last message that was not a kept one
        self.alerts = None                         # set by main(): the alerts shown with the state
        self.mould = {}                            # room -> its mould risk (mould.py), by watch_mould()

    def link(self, room, text):
        with self.lock:
            self.info[room]["link"] = text

    def message(self, room, name, payload, retained):
        now = int(time.time())
        with self.lock:
            if not retained:
                self.heard[room] = now
            if name in ("status", "ip", "version", "board", "sensor_type"):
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

    def firmware(self):
        """The version this PC would build; git is asked at most every 30 s."""
        if time.time() - self.built[0] > 30:
            self.built = (time.time(), firmware_version(), {r: room_build(r) for r in self.rooms})
        return self.built[1], self.built[2]

    def state(self):
        firmware, builds = self.firmware()
        alerts = self.alerts.now() if self.alerts else []
        with self.lock:
            return {
                "now": int(time.time()),
                "alerts": alerts,
                "firmware": firmware,
                # "build": what platformio.ini makes for the room, to compare with what the board reports
                "rooms": [{"name": r, **self.info[r], "values": self.latest[r], "build": builds.get(r, {}),
                           "mould": self.mould.get(r)} for r in self.rooms],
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

    def export_rows(self, rng, end):
        span, _ = RANGES[rng]
        with self.lock:
            return [(t, device, name, value, "", "") for t, device, name, value in self.db.execute(
                "SELECT t, device, name, value FROM points WHERE t >= ? AND t < ? ORDER BY t",
                (end - span, end))]


class History:
    """What the graphs show: the NAS's history when it can be read, else our own recordings."""

    def __init__(self, store, nas):
        self.store, self.nas = store, nas

    def _nas(self, rng, end):
        if not self.nas:
            return None
        return self.nas.read(end - RANGES[rng][0], end)

    def _why_local(self):
        if not self.nas:
            return "none"                    # no NAS account in secrets.ini
        return self.nas.problem or "the NAS did not answer"

    def graphs(self, rng, end):
        got = self._nas(rng, end)
        if got is None:
            return {**self.store.history(rng, end), "source": "pc", "nas": self._why_local()}
        nas_step, by_series = got
        span, step = RANGES[rng]
        series = {}
        for (room, name), rows in by_series.items():
            if nas_step:                     # per hour or per day: [t, mean, lowest, highest]
                points = [[r[0], round(r[1], 2), round(r[2], 2), round(r[3], 2)] for r in rows]
            else:                            # every stored point: gather them per graph point
                buckets = {}
                for t, value in rows:
                    buckets.setdefault(t // step * step, []).append(value)
                points = [[b, round(sum(v) / len(v), 2), round(min(v), 2), round(max(v), 2)]
                          for b, v in sorted(buckets.items())]
            series.setdefault(name, {})[room] = points
        return {"from": end - span, "to": end, "step": nas_step or step, "rooms": self.store.rooms,
                "series": series, "source": "nas", "nas": "ok"}

    def export(self, rng, end):
        got = self._nas(rng, end)
        if got is None:
            rows = self.store.export_rows(rng, end)
        else:
            nas_step, by_series = got
            rows = []
            for (room, name), points in by_series.items():
                for p in points:
                    rows.append((p[0], room, name, p[1], p[2], p[3]) if nas_step
                                else (p[0], room, name, p[1], "", ""))
            rows.sort(key=lambda r: (r[0], r[1], r[2]))
        out = io.StringIO()
        writer = csv.writer(out, lineterminator="\n")
        # lowest and highest are filled in where a row is the mean of an hour or a day
        writer.writerow(["time", "room", "name", "value", "lowest", "highest"])
        for t, room, name, value, low, high in rows:
            writer.writerow([time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(t)), room, name, value, low, high])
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

    def start(self, names, force=()):
        """None if the run started, otherwise why not. force: rooms whose sensor type may change."""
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
        threading.Thread(target=self._run, args=(pio, names, set(force)), daemon=True).start()
        return None

    def _say(self, text):
        with self.lock:
            self.log.append(text)

    def _run(self, pio, names, force):
        try:
            for name in names:
                try:
                    ok = ota.update_room(pio, self.host, self.port, name, self.rooms[name], say=self._say,
                                         force=name in force)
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


def watch(store, alerts, stopping):
    """Checks the alerts every 10 s, for as long as the dashboard runs."""
    while not stopping.wait(10):
        try:
            with store.lock:
                heard = dict(store.heard)
            raised, cleared = alerts.check(store.state()["rooms"], heard)
            for room, text in raised:
                print("%s  ALERT  %s: %s" % (time.strftime("%H:%M:%S"), room, text))
            for room, text in cleared:
                print("%s  ok     %s: %s" % (time.strftime("%H:%M:%S"), room, text))
        except Exception as e:                  # a fault here must not end the watching
            print("alert check failed: %s" % e)


def watch_mould(store, history, stopping):
    """Works out every room's mould risk from its last 24 h of humidity, every 5 minutes."""
    wait = 3
    while not stopping.wait(wait):
        wait = 300
        try:
            day = history.graphs("day", int(time.time()) + 1)
            found = {}
            for room, points in day["series"].get("humidity", {}).items():
                if points:
                    risk = mould_risk(points, day["step"])
                    found[room] = {**risk, "text": describe(risk)}
            with store.lock:
                store.mould = found
        except Exception as e:                  # a fault here must not end the watching
            print("mould check failed: %s" % e)


def make_handler(store, history, alerts, updater, port):
    # A page of another site, open in the same browser, must not be able to
    # start an update: only requests from this page itself are taken.
    own = ("http://localhost:%d" % port, "http://127.0.0.1:%d" % port)

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            path = urlparse(self.path).path
            if (path not in ("/api/ota", "/api/alerts", "/api/alerts/test")
                    or self.headers.get("Origin") not in own or self.headers.get("X-Sensorboard") != "1"):
                self.send_error(403)
                return
            try:
                length = int(self.headers.get("Content-Length", "0") or 0)
                if length > 65536:
                    raise ValueError
                body = json.loads(self.rfile.read(length) or b"{}")
                if not isinstance(body, dict):
                    raise ValueError
                if path == "/api/alerts":
                    try:
                        answer = {"error": None, "settings": alerts.save(body)}
                    except SettingsRefused as e:
                        answer = {"error": str(e)}
                elif path == "/api/alerts/test":
                    answer = {"error": notify("Room sensors: test", "Notifications from the dashboard work.",
                                              wait=True)}
                else:
                    names = [str(n) for n in body.get("rooms", [])]
                    force = [str(n) for n in body.get("force", [])]
                    answer = {"error": updater.start(names, force)}
            except (ValueError, AttributeError, TypeError):
                self.send_error(400)
                return
            self.reply(json.dumps(answer), "application/json")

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
            elif url.path == "/api/alerts":
                self.reply(json.dumps(alerts.overview()), "application/json")
            elif url.path == "/api/history":
                self.reply(json.dumps(history.graphs(rng, end)), "application/json")
            elif url.path == "/api/export.csv":
                self.reply(history.export(rng, end), "text/csv; charset=utf-8",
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
    account = load_nas()
    nas = NasHistory(rooms=rooms, **account) if account else None
    history = History(store, nas)
    alerts = Alerts(rooms, DATA, store.db, store.lock)
    store.alerts = alerts
    threading.Thread(target=watch, args=(store, alerts, stopping), daemon=True).start()
    threading.Thread(target=watch_mould, args=(store, history, stopping), daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", args.port),
                                 make_handler(store, history, alerts, updater, args.port))
    print("Sensor dashboard on %s  (Ctrl+C stops it)" % address)
    print("Reading %d rooms from the broker at %s:%d" % (len(rooms), host, port))
    if nas:
        print("History from the NAS at %s, as the account \"%s\"" % (account["url"], account["user"]))
    else:
        print("History: only what this PC records (no NAS account under [nas] in secrets.ini)")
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
