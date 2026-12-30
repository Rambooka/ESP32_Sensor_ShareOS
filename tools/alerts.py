"""Alerts of the dashboard: a room passes a limit, or a board goes offline.

The dashboard calls check() every few seconds with what it knows about the
rooms. An alert is raised once, stays while its cause lasts and is cleared
when the cause is gone; both moments go into the log (SQLite, next to the
recorded values) and a raise also shows a Windows notification.

Settings are in tools/data/alerts.json, written from the dashboard page:

    {"offline_minutes": 5, "notify": true,
     "limits": {"*":              {"humidity": {"max": 70}},
                "hannah-bedroom": {"humidity": {"max": 90}}},
     "mould_alert": true}

"*" holds the limits for every room; a room's own entry replaces single
values of it.
"""
import json
import os
import subprocess
import sys
import threading
import time

# what can have limits: name of the value -> (label, unit, digits, margin).
# An alert ends only when the value is back inside the limit by the margin, so
# a value that hovers at the limit does not raise it over and over.
LIMIT_KINDS = {
    "temperature": ("temperature", "°C", 1, 0.3),
    "humidity": ("humidity", "%", 1, 1.0),
    "rssi": ("WiFi signal", "dBm", 0, 2.0),
}
DEFAULTS = {"offline_minutes": 5, "notify": True, "limits": {}, "mould_alert": True}
# what the log says when an alert of this kind is over
ENDED = {"offline": "online again", "broker": "online again", "mould": "mould risk no longer high"}
BROKER_WAIT = 90         # seconds without the broker before that is an alert
LOG_KEEP = 500           # log lines kept

# Shows a Windows notification. The texts come in through the environment and
# are escaped there, so nothing in them can become part of the script.
TOAST = r"""
$ErrorActionPreference = 'Stop'
[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null
[Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom.XmlDocument, ContentType = WindowsRuntime] | Out-Null
$title = [System.Security.SecurityElement]::Escape($env:SB_TITLE)
$body = [System.Security.SecurityElement]::Escape($env:SB_BODY)
$xml = New-Object Windows.Data.Xml.Dom.XmlDocument
$xml.LoadXml("<toast><visual><binding template='ToastGeneric'><text>$title</text><text>$body</text></binding></visual></toast>")
$toast = New-Object Windows.UI.Notifications.ToastNotification $xml
$app = '{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\WindowsPowerShell\v1.0\powershell.exe'
[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($app).Show($toast)
"""


def notify(title, body, wait=False):
    """A Windows notification; None if it was handed over, else why not.

    With wait the answer says whether Windows took it (used by the test button).
    """
    if sys.platform != "win32":
        return "notifications are only built for Windows"
    env = dict(os.environ, SB_TITLE=title[:120], SB_BODY=body[:400])
    try:
        proc = subprocess.Popen(
            ["powershell", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", TOAST],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except OSError as e:
        return "PowerShell could not be started (%s)" % e
    if not wait:
        threading.Thread(target=proc.communicate, daemon=True).start()   # just collect it when done
        return None
    try:
        _, err = proc.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        proc.kill()
        return "Windows did not answer in time"
    if proc.returncode != 0:
        lines = err.decode("utf-8", "replace").strip().splitlines()
        return "Windows refused the notification" + (": " + lines[0] if lines else "")
    return None


class SettingsRefused(Exception):
    pass


def clean_settings(raw, rooms):
    """The settings as the page sent them, checked; SettingsRefused says what is wrong."""
    if not isinstance(raw, dict):
        raise SettingsRefused("not a settings object")
    try:
        minutes = int(raw.get("offline_minutes", DEFAULTS["offline_minutes"]))
    except (TypeError, ValueError):
        raise SettingsRefused("the minutes must be a whole number")
    if not 0 <= minutes <= 1440:
        raise SettingsRefused("the minutes must be between 0 and 1440")
    limits = {}
    given = raw.get("limits") or {}
    if not isinstance(given, dict):
        raise SettingsRefused("limits: not an object")
    for who, kinds in given.items():
        if who != "*" and who not in rooms:
            continue                              # a room that no longer exists
        if not isinstance(kinds, dict):
            raise SettingsRefused("limits of %s: not an object" % who)
        for kind, pair in kinds.items():
            if kind not in LIMIT_KINDS or not isinstance(pair, dict):
                continue
            kept = {}
            for end in ("min", "max"):
                value = pair.get(end)
                if value is None or value == "":
                    continue
                try:
                    value = float(value)
                except (TypeError, ValueError):
                    raise SettingsRefused("%s, %s %s: not a number" % (who, kind, end))
                if value != value or abs(value) > 1e6:
                    raise SettingsRefused("%s, %s %s: not a usable number" % (who, kind, end))
                kept[end] = value
            if "min" in kept and "max" in kept and kept["min"] >= kept["max"]:
                raise SettingsRefused("%s, %s: the lowest must be below the highest"
                                      % ("all rooms" if who == "*" else who, LIMIT_KINDS[kind][0]))
            if kept:
                limits.setdefault(who, {})[kind] = kept
    return {"offline_minutes": minutes, "notify": bool(raw.get("notify", True)), "limits": limits,
            "mould_alert": bool(raw.get("mould_alert", True))}


class Alerts:
    def __init__(self, rooms, data_dir, db, db_lock):
        self.rooms = list(rooms)
        self.path = data_dir / "alerts.json"
        self.db, self.db_lock = db, db_lock
        self.lock = threading.Lock()
        self.active = {}             # (room, kind) -> {"room", "kind", "text", "since"}
        self.started = time.time()
        self.broker_gone = None      # since when no room has a connection to the broker
        self.settings = dict(DEFAULTS)
        try:
            self.settings = clean_settings(json.loads(self.path.read_text(encoding="utf-8")), self.rooms)
        except (OSError, ValueError, SettingsRefused):
            pass                     # no file yet, or one that cannot be used: the defaults
        with self.db_lock:
            self.db.execute("CREATE TABLE IF NOT EXISTS alerts (t INTEGER, room TEXT, text TEXT, raised INTEGER)")
            self.db.commit()

    # ----- settings -----

    def save(self, raw):
        settings = clean_settings(raw, self.rooms)
        tmp = self.path.with_suffix(".tmp")
        tmp.write_text(json.dumps(settings, indent=1), encoding="utf-8")
        os.replace(tmp, self.path)
        with self.lock:
            self.settings = settings
        return settings

    def limit(self, room, kind):
        """(lowest, highest) for a room; each None when there is no limit."""
        limits = self.settings["limits"]
        merged = dict(limits.get("*", {}).get(kind, {}))
        merged.update(limits.get(room, {}).get(kind, {}))
        return merged.get("min"), merged.get("max")

    # ----- what the page shows -----

    def now(self):
        with self.lock:
            return sorted(self.active.values(), key=lambda a: a["since"])

    def overview(self):
        with self.db_lock:
            rows = self.db.execute("SELECT t, room, text, raised FROM alerts ORDER BY rowid DESC LIMIT 30").fetchall()
        with self.lock:
            settings = json.loads(json.dumps(self.settings))
        return {
            "settings": settings,
            "kinds": {k: {"label": v[0], "unit": v[1]} for k, v in LIMIT_KINDS.items()},
            "log": [{"t": t, "room": room, "text": text, "raised": bool(raised)} for t, room, text, raised in rows],
        }

    # ----- checking -----

    def _log(self, room, text, raised):
        with self.db_lock:
            self.db.execute("INSERT INTO alerts VALUES (?, ?, ?, ?)", (int(time.time()), room, text, int(raised)))
            self.db.execute("DELETE FROM alerts WHERE rowid <= (SELECT MAX(rowid) FROM alerts) - ?", (LOG_KEEP,))
            self.db.commit()

    def check(self, rooms, heard):
        """rooms: the "rooms" list of the dashboard's state; heard: {room: time of its last own message}."""
        now = time.time()
        with self.lock:
            settings = self.settings
        found = {}                                   # (room, kind) -> (text, side of the limit)

        linked = [r for r in rooms if r["link"] == "ok"]
        if rooms and not linked:
            self.broker_gone = self.broker_gone or now
            if now - self.broker_gone > BROKER_WAIT:
                found[("*", "broker")] = ("this PC cannot reach the MQTT broker on the NAS", None)
        else:
            self.broker_gone = None

        minutes = settings["offline_minutes"]
        for r in linked:
            room = r["name"]
            if r["status"] is None:
                continue                             # never seen: no board in this room yet
            mould = r.get("mould")                   # from the last 24 h, so it holds while a board is offline
            if settings["mould_alert"] and mould and mould["level"] in ("high", "very high"):
                found[(room, "mould")] = ("mould risk %s: %s" % (mould["level"], mould["text"]), None)
            if r["status"] == "offline":
                found[(room, "offline")] = ("offline: the board is gone from the broker", None)
                continue                             # its values are old, no use checking them
            last = heard.get(room) or self.started
            if minutes and now - last > minutes * 60:
                found[(room, "offline")] = ("no values for %d minutes" % ((now - last) // 60), None)
                continue
            for kind, (label, unit, digits, margin) in LIMIT_KINDS.items():
                if kind not in r["values"]:
                    continue
                value = r["values"][kind][0]
                low, high = self.limit(room, kind)
                # an alert that is on ends only once the value is inside the limit by the margin
                side = self.active.get((room, kind), {}).get("side")
                if high is not None and (value > high or (side == "max" and value > high - margin)):
                    found[(room, kind)] = ("%s %.*f %s is above %g %s" % (label, digits, value, unit, high, unit), "max")
                elif low is not None and (value < low or (side == "min" and value < low + margin)):
                    found[(room, kind)] = ("%s %.*f %s is below %g %s" % (label, digits, value, unit, low, unit), "min")

        raised, cleared = [], []
        with self.lock:
            for key, (text, side) in found.items():
                if key in self.active:
                    self.active[key]["text"] = text   # the value moves on while the alert lasts
                else:
                    self.active[key] = {"room": key[0], "kind": key[1], "text": text, "since": int(now), "side": side}
                    raised.append((key[0], text))
            for key in [k for k in self.active if k not in found]:
                del self.active[key]
                if key[1] in LIMIT_KINDS and (key[0], "offline") in found:
                    continue                      # the board went offline: its value did not come back
                cleared.append((key[0], ENDED.get(key[1]) or "%s alert ended" % LIMIT_KINDS[key[1]][0]))
        for room, text in raised:
            self._log(room, text, True)
        for room, text in cleared:
            self._log(room, text, False)
        if raised and settings["notify"]:
            name = lambda room: "Dashboard" if room == "*" else room   # noqa: E731
            if len(raised) == 1:
                notify("Room sensors: " + name(raised[0][0]), raised[0][1])
            else:
                notify("Room sensors: %d alerts" % len(raised),
                       "\n".join("%s: %s" % (name(room), text) for room, text in raised[:4]))
        return raised, cleared
