# Sensor history: a day of many series gets no answer (400 "invalid values" after 60 s)

Posted as https://github.com/UniqueDroid/ShareOS/issues/374 on
2027-01-01. Measured on a real box from a PC in the same network; the source
was read at `0a851e0c` (v0.4.0-beta.6 plus 8 commits). Nothing was changed or
run on the box itself.

## What happens

Three ESP32 sensor boards publish to the box's MQTT broker, four series each
(temperature, humidity, dewpoint, rssi), one value per series every 30 s. That
is 12 series and about 2,800 points per series and day.

In **SensorBoard** (1.0.1) the **Day** view shows the cards with the current
values, no graphs, and after a minute the line

> The history cannot be read: invalid values

Week works. Seen on a phone; the same question sent from a script on a PC
fails in the same way (see the table).

## Measurements

`POST /_shareos/cgi/sensors`, one question at a time, nothing else asking on
purpose (another page may have asked in between, which explains the odd
second more or less):

| Question | Points in the answer | Size of the answer | Time |
| --- | ---: | ---: | ---: |
| `list` | | 1.5 KB | 0.6 to 1.2 s |
| `data`, 10 minutes, 1 series | 17 | 0.5 KB | 6.5 s |
| `data`, 1 day, 1 series | 2,790 | 64 KB | 6.6 s |
| `data`, 1 day, 2 series | 5,580 | 127 KB | 7.0 s |
| `data`, 1 day, 4 series | 11,185 | 249 KB | 10.5 s |
| `data`, 1 day, 8 series | 22,489 | 498 KB | 12.2 s |
| `data`, 1 day, 10 series | 28,098 | 625 KB | 15.4 s |
| `data`, 1 day, 11 series | about 30,900 | none | **400 `invalid values` after 60.8 s** |
| `data`, 1 day, 12 series (what the app asks) | about 33,700 | none | **400 `invalid values` after 60.5 s** |
| `data`, 12 hours, 12 series | 16,728 | 371 KB | 12.2 s |
| `data`, 1 week, 12 series (hourly) | 533 | 19 KB | 9.3 s |

Two things show in it:

1. **Above roughly 29,000 points there is no answer at all.** It is not
   slowness: 10 series take 15 s, 11 series get nothing in 60 s. 12 series
   over 12 hours are fine, so it is the number of points, not the number of
   series.
2. **Every `data` question costs about 6 s before the first point**, even for
   ten minutes of one series.

## Where I think it comes from

From reading the source; none of it was checked on the box.

- **The size of the answer.** `cmd_data()` in `usr/sbin/shareos-sensors`
  prints every point for spans up to two days, rpcd parses that text
  (`mqtt_call()` in `parts/rpc/mqtt.uc`) and hands it to the CGI over ubus. A
  ubus message may be 1 MiB at most, as far as I know. A point `[time, value]`
  is about 36 bytes in ubus's binary form, which puts the limit near 29,000
  points: between the 28,098 that work and the 30,900 that do not. rpcd then
  has no answer to give, `conn.call()` in `usr/share/shareos/app-cgi.uc`
  returns nothing after its 60 s, and the CGI answers with its `no_answer`
  text, `400 Bad Request` / `invalid values`.
- **The fixed 6 s.** `each_recent()` reads the whole of
  `/tmp/shareos-sensors/recent` line by line in ucode for every question: 26
  hours of all series, here about 37,000 lines. `from` only decides which
  lines are kept.
- **One question at a time.** `list` and `data` take the exclusive lock of
  `lock()`, like `tick`, so two pages wait for each other. And a question
  that the CGI has given up on still runs to its end on the box. Once, with
  three or four such questions in the queue, signing in to the web interface
  (`session login` over `/ubus`) took more than 20 s instead of 3 s, so rpcd
  itself seems to wait while a question runs.
- **The app asks for the whole day every minute.** `tick()` in SensorBoard's
  `app.js` calls `load()` again, for all series and the full 24 hours, while
  the page is open on Day. With the numbers above one open page keeps the box
  busy for a quarter of every minute.

## Suggestions

In the order in which they would have helped here:

1. **Never send more than the box can hand over.** For the single-point answer
   (`step: 0`) thin the points out above a size, for example to means of 2 or
   5 minutes with `step` set accordingly (the app can draw that already: it is
   what it gets for a week), or give the CGI a way around ubus for this one
   answer. A graph 500 px wide cannot show 2,800 points per line anyway.
2. **Say what went wrong.** "invalid values" sends the reader looking for a
   mistake in their request. A timeout or "too much data" would have pointed
   at the cause at once.
3. **Do not read the whole recent file.** It is in order of time: look for
   `from` by halving the file, or keep it in pieces per hour, or let `awk`
   filter it as `shorten()` already does.
4. **A shared lock for `list` and `data`**, the exclusive one only for what
   writes (`collect()` could stay with `tick`).
5. **SensorBoard:** on the minute tick ask only for the points since the last
   one it has and add them; say "loading" while the first answer is on its
   way (now the page is empty for that time).

## To reproduce

Publish 12 series at one value per 30 s for a day (or write such a
`recent` file), then ask `data` for all ids and the last 24 hours: no answer,
400 after 60 s. With 10 ids it answers.

## What I did on my side

The boards now publish every 2.5 minutes instead of every 30 s, a fifth of
the points. That brings a day of 12 series down to about 7,000 points, and 16
series in one call (the app's `PER_CALL`) to about 9,200. Somebody with more
sensors, or with sensors that send every few seconds, will reach the limit
again.
