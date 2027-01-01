# Request to ShareOS: let an app's page hand data to its scheduled tasks

Status: draft, 2027-01-01, **not sent**. Meant as an issue for
https://github.com/UniqueDroid/ShareOS. Written from reading the source of
v0.4.0-beta.6; nothing here was tried on a box.

**Not needed for SensorBoard Logic as now planned:** its rules run on the
ESP32 sensor boards (see `PROPOSAL.md`), so that app asks nothing new of
ShareOS. This draft is kept for the case that rules should one day run on
the box itself, for example rules across several rooms. The sections "Why"
and "What the app would do with it" describe that case.

## Summary

An app with the permission `cron` has two halves that cannot talk to each
other: the page in the browser, and the tasks on the box. The page has no way
to give a task its settings, and no way to read what a task wrote. This
request asks for one small bridge between the two, and for two smaller things
a task needs to act on sensor values.

## Why

The app behind this is **SensorBoard Logic** (`sensorboard-logic`, see
`PROPOSAL.md` next to this file): rules of the kind "if the humidity in a
room stays above 70 %, switch the ceiling fan on", with the sensor values of
the box's MQTT broker on one side and the Tuya devices of `ShareOS.tuya` on
the other. ShareOS already has both sides. What is missing is something that
runs the rules while no browser is open.

A scheduled task every 5 minutes is enough for that, and ShareOS has tasks.
But the rules are made in the page, and today they cannot reach the task.

The same gap affects any app whose task needs settings: which hosts HomePing
should check at night, when an app should send a daily summary, and so on.

## What is there today

| | Source | What it means for this |
| --- | --- | --- |
| A task runs as `app-<id>` in the app's data folder, mode 700 | `shareos-apps`, `cmd_run_job`, `data_dir` | Only the task can read or write there |
| `ShareOS.fs` reaches the account's folders | `parts/rpc/files.uc`: `.shareos` is refused | The page cannot write into the data folder |
| Accounts without "Files" get `userdata/<account>/<app>`, mode 700, the account's | `parts/rpc/trash.uc` | The task cannot read it |
| Sensor values for pages: `ShareOS.sensors.list()` | `cgi/sensors`, `shareos.appsensors` | Needs a grant; a task has none |
| Tuya for pages: `ShareOS.tuya` | `cgi/tuya`, `shareos.apptuya` | Needs a grant; a task has none |
| `/usr/sbin/shareos-tuya` is installed with mode 0755 | `package/shareos-tuya/shareos-tuya.mk` | A task can probably run it already, key on standard input |
| Messages from tasks: `shareos-app-notify` and a spool folder | `shareos-apps`, `shareos-app-notify` | The pattern this request follows |

## The request

### 1. A folder the page and the tasks share (needed)

A new permission, here called `appdata` (needs `files` and `cron`). For
**admin accounts only**: the folder belongs to the app on the whole box, not
to one account, and what is written there steers a task that runs without
anyone signed in.

In the page:

| Call | Result |
| --- | --- |
| `ShareOS.appdata.list()` | `[{name, size, time}]` |
| `ShareOS.appdata.read(name)` | the text |
| `ShareOS.appdata.write(name, text)` | `{ok: true}` |
| `ShareOS.appdata.remove(name)` | `{ok: true}` |

On the box the files lie in `APP_DATA/shared/`, so a task finds them in its
own folder and needs nothing new. Suggested limits:

- names `^[a-z0-9][a-z0-9._-]{0,63}$`, no folders below;
- text only, at most 256 KB a file, at most 16 files;
- written in one piece (temporary file, then rename), owner `app-<id>`,
  mode 600;
- an app reaches only its own folder: the grant names the app, as in the
  other services.

Where it would go, as far as the source shows: a CGI
`www-apps/_shareos/cgi/appdata` in the shape of `cgi/notify`, an rpcd object
`shareos.appdata` next to `shareos.apptuya` with `app_grant_perm(grant,
'appdata')`, `appdata` in `ADMIN_PERMS`, the SDK object in
`www-apps/_shareos/app.js`, the permission in `shareos-apps` (known
permissions, "needs files", the texts `PERM_TAG` / `PERM_TXT`), and a case
in `tests/test-sysperms.sh`.

Removing the app already deletes the data folder, so nothing is left behind.

### 2. Sensor values for a task (wanted)

A task of an app with the permission `sensors` should get the current values
without an MQTT account. Today it would need a broker device with full
rights and that device's password in its folder, only to read what the box
already holds in memory.

Simplest shape: before the task starts, `run-job` writes the answer of
`shareos-sensors list` into a file only the app's user can read, and hands
its path over as `SHAREOS_SENSORS`, the way `SHAREOS_NOTIFY_DIR` is handed
over for `notify`. That list comes from memory and does not wake a drive.

The history (`data`) is not needed in a task.

### 3. Tuya in a task (a decision more than a change)

`shareos-tuya` can be run by any user on the box. A task of an app with the
permission `tuya` would call it as the CGI does:

```sh
shareos-tuya set 192.168.1.40 <device id> - 3.3 '{"1":true}' < keyfile
```

The request is to say whether that is meant to be allowed for tasks of apps
with the permission `tuya`, and to write it into the apps README if so. If
it should be limited to such apps, the program needs a check; today the
permission only guards the CGI.

The device's local key would lie in `APP_DATA/shared/` (part 1), readable by
the app's user only. That is a safer place than the account's folder, where
TuyaPulse keeps the keys today.

### 4. Nice to have: the page sees its tasks

`ShareOS.jobs.status()` with the last run of each task (time, duration, exit
code) and `ShareOS.jobs.run(id)`, for admins, so that a saved rule takes
effect at once and the page can say "rules last ran 3 minutes ago". The
admin interface has both under APPS > Tasks (`job_run`, `job_log`); this
would open them to the app's own page for its own tasks.

## What is not asked for

- A shorter schedule than 5 minutes. A fan on humidity does not need it.
- Writing to the broker, or the text topics of a sensor.
- A service that stays running. A task every 5 minutes with a time limit of
  60 seconds is all the app needs.

## What the app would do with it

`app.json`:

```json
{
  "permissions": ["files", "sensors", "tuya", "status", "notify", "cron", "appdata"],
  "jobs": [
    { "id": "rules", "name": "Run the rules", "command": "jobs/rules.sh",
      "schedule": "*/5 * * * *", "timeout": 60 }
  ]
}
```

- The page writes `rules.json` (the rules and, for the devices they use,
  address, device id, local key, protocol) with `ShareOS.appdata.write`.
- The task reads `shared/rules.json` and `$SHAREOS_SENSORS`, decides, calls
  `shareos-tuya` for the devices whose state must change, sends a message
  with `shareos-app-notify` when a rule asks for it, and writes
  `shared/state.json` and `shared/log.json`.
- The page reads those two files and shows them.

## Questions

1. Is a shared folder the shape you would choose, or would you rather have
   the page's settings handed to a task another way?
2. May a task rely on `ucode` being there, besides `/bin/sh` and BusyBox? The
   rules need JSON and a little arithmetic, which is hard in plain shell.
3. Should `appdata` be open to every account instead, with a folder per
   account? For this app it would not help (its tasks act for the whole box),
   but it may fit other apps better.

## Offer

The changes are small and follow code that is already there. A pull request
with the CGI, the rpcd object, the SDK part, the README text and the test
case can be prepared if that helps.
