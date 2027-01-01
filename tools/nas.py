"""The sensor history the NAS keeps, read the way its SensorBoard app reads it.

ShareOS gives the history only to its own apps:

1. Sign in to the NAS web interface (POST /ubus, "session login", then
   "shareos.me bind"), as a NAS account from secrets.ini [nas].
2. Ask for a grant for the app "sensorboard" ("shareos.files app_grant").
   A grant is a random token, good for 8 hours.
3. With the grant, ask the apps web server (port 8081):
   POST /_shareos/cgi/sensors?g=<grant>   {"op": "list"}  or
                                           {"op": "data", "ids": [...], "from": t, "to": t}

So the SensorBoard app must be installed on the NAS and the account must be
allowed to use it. The grant also opens that account's folders on the NAS;
it is kept in memory only and never written anywhere.
"""
import json
import threading
import time
import urllib.error
import urllib.request

ZERO_SID = "0" * 32
APP = "sensorboard"
PER_CALL = 16            # series per request, a limit of the NAS
# Up to 2 days the NAS hands out every stored point, up to 2,880 a day per
# series. An answer of about 29,000 points or more never comes (seen on
# 2027-01-01: a day of 11 series), and the NAS then loses the sign-ins of
# its web interface as well. 4 series of 2 days stay well below that.
DETAIL_SPAN = 2 * 86400
PER_CALL_DETAIL = 4
LIST_AGE = 60            # seconds the list of series is used again
RETRY = 60               # seconds until the next try after the NAS did not answer


class NasError(Exception):
    pass


class NasHistory:
    """read(start, end) returns the history, or None with the reason in .problem."""

    def __init__(self, url, apps_url, user, password, rooms):
        self.url, self.apps_url = url.rstrip("/"), apps_url.rstrip("/")
        self.user, self.password = user, password
        self.rooms = set(rooms)
        self.lock = threading.Lock()
        self.grant = None
        self.series, self.listed = None, 0
        self.problem = None          # why the last read gave nothing
        self.blocked = False         # the NAS refused the account: do not try again
        self.wait_until = 0
        self.calls = 0

    # ----- the two kinds of request -----

    def _post(self, url, body):
        req = urllib.request.Request(url, json.dumps(body).encode("utf-8"),
                                     {"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=20) as r:
                return r.status, json.loads(r.read().decode("utf-8") or "null")
        except urllib.error.HTTPError as e:
            try:
                return e.code, json.loads(e.read().decode("utf-8") or "null")
            except ValueError:
                return e.code, None
        except ValueError:
            raise NasError("the NAS gave an answer that is not JSON")

    def _rpc(self, sid, obj, method, args):
        """One call of the NAS web interface; the answer, or NasError."""
        self.calls += 1
        status, j = self._post(self.url + "/ubus", {
            "jsonrpc": "2.0", "id": self.calls, "method": "call", "params": [sid, obj, method, args]})
        if status != 200 or not isinstance(j, dict):
            raise NasError("the NAS web interface answered HTTP %s" % status)
        if j.get("error"):
            raise NasError(str(j["error"].get("message", "refused")))
        result = j.get("result") or [1]
        if result[0] == 6:
            raise NasError("no permission")
        if result[0] != 0:
            raise NasError("error %s" % result[0])
        data = result[1] if len(result) > 1 and isinstance(result[1], dict) else {}
        if data.get("error"):
            raise NasError(str(data["error"]))
        return data

    # ----- signing in -----

    def _new_grant(self):
        """Signs in, fetches a grant, signs out again. Wrong account details block further tries:
        the NAS locks an account for 10 minutes after 5 wrong passwords."""
        try:
            sid = self._rpc(ZERO_SID, "session", "login",
                            {"username": self.user, "password": self.password, "timeout": 300})["ubus_rpc_session"]
        except NasError as e:
            self.blocked = True
            raise NasError("the NAS did not accept the account \"%s\" (%s); "
                           "check [nas] in secrets.ini and start the dashboard again" % (self.user, e))
        except KeyError:
            raise NasError("the NAS gave no session")
        try:
            try:
                self._rpc(sid, "shareos.me", "bind", {"username": self.user, "password": self.password})
            except NasError as e:
                self.blocked = True
                raise NasError("the NAS did not accept the account \"%s\" (%s); "
                               "check [nas] in secrets.ini and start the dashboard again" % (self.user, e))
            try:
                grant = self._rpc(sid, "shareos.files", "app_grant", {"app": APP}).get("grant")
            except NasError as e:
                self.blocked = True
                raise NasError("the account \"%s\" cannot use the SensorBoard app on the NAS (%s); install "
                               "the app and allow it for this account, then start the dashboard again"
                               % (self.user, e))
            if not grant:
                raise NasError("the NAS gave no grant")
            return grant
        finally:
            try:
                self._rpc(sid, "session", "destroy", {"ubus_rpc_session": sid})
            except (NasError, OSError):
                pass

    def _ask(self, body):
        """One question to the sensors service; a grant that ran out is renewed once."""
        for attempt in (1, 2):
            if not self.grant:
                self.grant = self._new_grant()
            status, j = self._post("%s/_shareos/cgi/sensors?g=%s" % (self.apps_url, self.grant), body)
            if status == 403 and attempt == 1:
                self.grant = None
                continue
            if status != 200 or not isinstance(j, dict):
                raise NasError("the NAS sensors service answered HTTP %s" % status)
            if j.get("error"):
                raise NasError(str(j["error"]))
            return j
        raise NasError("the NAS refused the grant")

    # ----- what the dashboard asks for -----

    def _series(self):
        """{id: (room, name)} of the series of our rooms."""
        if self.series is None or time.time() - self.listed > LIST_AGE:
            listed = self._ask({"op": "list"})
            self.series = {int(s["id"]): (s["device"], s["name"]) for s in listed.get("series", [])
                           if s.get("device") in self.rooms}
            self.listed = time.time()
        return self.series

    def read(self, start, end):
        """(step, {(room, name): rows}) or None.

        step 0: rows are [time, value], every stored point (periods up to 2 days).
        Otherwise rows are [time, mean, lowest, highest] per hour (3600) or day (86400).
        """
        with self.lock:
            if self.blocked:
                return None
            if time.time() < self.wait_until:
                return None
            try:
                series = self._series()
                ids = sorted(series)
                step, out = 0, {}
                per_call = PER_CALL_DETAIL if end - start <= DETAIL_SPAN else PER_CALL
                for i in range(0, len(ids), per_call):
                    part = self._ask({"op": "data", "ids": ids[i:i + per_call], "from": int(start), "to": int(end)})
                    step = int(part.get("step") or 0)
                    for sid, rows in (part.get("series") or {}).items():
                        if int(sid) in series and rows:
                            out[series[int(sid)]] = rows
                self.problem = None
                return step, out
            except NasError as e:
                self.problem = str(e)
            except (OSError, ValueError, KeyError, TypeError) as e:
                self.problem = "the NAS did not answer (%s)" % e
            if not self.blocked:
                self.wait_until = time.time() + RETRY
            return None
