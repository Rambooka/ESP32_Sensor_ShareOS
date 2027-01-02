'use strict';

/**
 * SensorBoard Logic – rules that let a room sensor switch Tuya devices
 * ("when the temperature goes above 26 °C, switch the fan on").
 * The sensors are the ESP32 boards of https://github.com/Rambooka/ESP32_Sensor_ShareOS.
 *
 * The rules RUN ON THE SENSOR BOARD, from the board's own values, and the board
 * talks to the Tuya device itself. This page only sets them up:
 *   smarthome/sensorboard-logic.json      the rules per sensor, where the boards are, the place of the house
 *   smarthome/sensorboard-logic-log.json  what the boards reported, newest last
 *   smarthome/tuya_devices.json           read only: the devices of the TuyaPulse app
 * in the personal folder of the box (ShareOS.fs, permission "files").
 *
 * A web app has no program of its own on the box, so the browser sends the
 * rules to the board over the home network (http://<board>/rules). That is why
 * sending needs a browser at home and ShareOS opened with http://.
 *
 * A board takes rules only when they are signed with a key made from the
 * approval password (the one of the Firmware Store), and the rules travel
 * encrypted, because they carry the local keys of the Tuya devices:
 *   sign key   = hex text of HMAC-SHA256(password, "sensorfw-rules-mac")
 *   crypt key  = first 16 bytes of HMAC-SHA256(password, "sensorfw-rules-enc")
 *   body       = hex of 16 random bytes + AES-128-CTR(rules text), those bytes the first counter
 *   sig        = HMAC-SHA256(sign key, "rules\n<room>\n<serial>\n" + body)
 * The serial rises with every send, so an old set cannot be sent again.
 */

const SOS = window.ShareOS || null;
const FS = (SOS && SOS.fs) || null;
// A window gets its access to the folders of the box from ShareOS when it is
// opened there, for 8 hours. ShareOS opens it without that access when its
// own sign-in has run out. Say what helps in each case.
const NO_ACCESS = new URLSearchParams(location.search).has('origin')
  ? 'ShareOS opened this window without access to the folders of the box. That happens when the sign-in to ShareOS has run out: sign in to ShareOS again, then open SensorBoard Logic from there. Reloading this window does not help.'
  : 'SensorBoard Logic has to be opened from ShareOS, which gives it access to the folder of the box where it keeps the rules. Open it from the apps of the box.';
const RAN_OUT = 'the access of this window to the box has run out (it lasts 8 hours). Close this window, sign in to ShareOS if it asks, and open SensorBoard Logic from there again.';
const NAS = (SOS && SOS.sensors) || null;
const TUYA = (SOS && SOS.tuya) || null;
const USER = (SOS && SOS.user) || 'guest';
const LOCALE = !SOS || !SOS.lang || SOS.lang === 'en' ? 'en-GB' : SOS.lang;
const $ = (id) => document.getElementById(id);
const esc = (s) => String(s == null ? '' : s).replace(/[&<>'"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', "'": '&#39;', '"': '&quot;' }[c]));

const DIR = 'smarthome', FILE = 'sensorboard-logic.json', LOG_FILE = 'sensorboard-logic-log.json', TUYA_FILE = 'tuya_devices.json';
const MAX_LOG = 2000;          // entries kept
const SHOWN_LOG = 300;         // entries listed
const HOLD_MINUTES = [15, 30, 60, 120, 240, 480, 720, 1440];   // how long a rule can be held by hand
const POLL_MS = 20000;         // how often the boards are asked while the app is open
const FRESH = 600;             // a room with a value on the box in the last 10 minutes has its board switched on
const RESCAN_MS = 600000;      // the network is searched again at the earliest after this, for the same rooms
const NET_RE = /^\d{1,3}\.\d{1,3}\.\d{1,3}$/;
const ADDR_RE = /^[A-Za-z0-9.-]{1,60}(:\d{1,5})?$/;
const ROOM_RE = /^[a-z][a-z0-9_-]{0,31}$/;
// what a board can hold (its firmware says so too, in GET /rules)
const LIMITS = { rules: 8, devices: 8, dps: 96, text: 3072, name: 40 };

// the values a rule can watch: as the board names them
const KINDS = {
  temperature: { label: 'temperature', unit: '°C', step: 0.5, gap: 1 },
  humidity: { label: 'humidity', unit: '%', step: 1, gap: 5 },
  dewpoint: { label: 'dew point', unit: '°C', step: 0.5, gap: 1 },
  pressure: { label: 'air pressure', unit: 'hPa', step: 1, gap: 2 },
  rssi: { label: 'WiFi signal', unit: 'dBm', step: 1, gap: 5 }
};
const EVENTS = { rules: 'new rules', started: 'rule started', ended: 'rule ended', set: 'device switched', already: 'device was already so',
  failed: 'failed', would: 'would have switched', test: 'tried from the app', hold: 'held by hand' };
// days of the week as the board counts them (0: Sunday), listed from Monday on
const DAY_NAMES = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'], DAY_ORDER = [1, 2, 3, 4, 5, 6, 0], EVERY_DAY = 127;
const SUN = { rise: 'sunrise', set: 'sunset' };

// The board works out the hours of a rule itself and needs the time zone in
// POSIX form for that (with the daylight-saving rule inside).
const EU = 'CET-1CEST,M3.5.0,M10.5.0/3', EET = 'EET-2EEST,M3.5.0/3,M10.5.0/4', US = ',M3.2.0,M11.1.0', AU = ',M10.1.0,M4.1.0/3';
const ZONES = {
  'UTC': 'UTC0', 'Etc/UTC': 'UTC0',
  'Pacific/Auckland': 'NZST-12NZDT,M9.5.0,M4.1.0/3', 'Pacific/Chatham': '<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45', 'Pacific/Fiji': '<+12>-12',
  'Australia/Sydney': 'AEST-10AEDT' + AU, 'Australia/Melbourne': 'AEST-10AEDT' + AU, 'Australia/Hobart': 'AEST-10AEDT' + AU, 'Australia/Canberra': 'AEST-10AEDT' + AU,
  'Australia/Brisbane': 'AEST-10', 'Australia/Adelaide': 'ACST-9:30ACDT' + AU, 'Australia/Darwin': 'ACST-9:30', 'Australia/Perth': 'AWST-8',
  'Europe/London': 'GMT0BST,M3.5.0/1,M10.5.0', 'Europe/Dublin': 'IST-1GMT0,M10.5.0,M3.5.0/1', 'Europe/Lisbon': 'WET0WEST,M3.5.0/1,M10.5.0',
  'Europe/Berlin': EU, 'Europe/Paris': EU, 'Europe/Amsterdam': EU, 'Europe/Brussels': EU, 'Europe/Rome': EU, 'Europe/Madrid': EU, 'Europe/Vienna': EU,
  'Europe/Zurich': EU, 'Europe/Stockholm': EU, 'Europe/Oslo': EU, 'Europe/Copenhagen': EU, 'Europe/Prague': EU, 'Europe/Warsaw': EU, 'Europe/Budapest': EU,
  'Europe/Helsinki': EET, 'Europe/Athens': EET, 'Europe/Kyiv': EET, 'Europe/Kiev': EET, 'Europe/Riga': EET, 'Europe/Tallinn': EET, 'Europe/Vilnius': EET,
  'America/New_York': 'EST5EDT' + US, 'America/Toronto': 'EST5EDT' + US, 'America/Chicago': 'CST6CDT' + US, 'America/Denver': 'MST7MDT' + US,
  'America/Phoenix': 'MST7', 'America/Los_Angeles': 'PST8PDT' + US, 'America/Vancouver': 'PST8PDT' + US, 'America/Anchorage': 'AKST9AKDT' + US,
  'Pacific/Honolulu': 'HST10', 'Asia/Tokyo': 'JST-9', 'Asia/Seoul': 'KST-9', 'Asia/Shanghai': 'CST-8', 'Asia/Hong_Kong': 'HKT-8',
  'Asia/Singapore': '<+08>-8', 'Asia/Kolkata': 'IST-5:30', 'Asia/Dubai': '<+04>-4', 'Africa/Johannesburg': 'SAST-2'
};

let root = null;                                   // the personal folder of the box
let cfg = { format: 1, tz: '', place: null, boards: {}, devices: [], rooms: {} };
let tuyaPulse = [];                                // the devices of the TuyaPulse app
let tuyaProblem = '';
let hints = {};                                    // room -> address, from the Firmware Store's list
let log = [];
let logKeys = new Set();
let live = {};                                     // room -> { info, rules, at } or { info: null, error }
let nas = {};                                      // room -> { time, temperature, humidity, ... }: what the box has
let nasOrder = [];
let nasNow = 0;
let deviceState = {};                              // device id -> { dps } or { error }
let scanning = false, scanned = 0, scannedFor = '';
let tab = 'rules';
const TABS = ['rules', 'timeline', 'devices', 'log'];
// the timeline: the values of one sensor with the times its rules were active
let tl = { room: '', range: 'day', data: null, key: '', at: 0, problem: '' };
let working = false;                               // a send is running: no polling meanwhile
let pass = '';                                     // the approval password, kept until the page is closed

const keep = {
  get(k) { try { return localStorage.getItem('sblogic_' + k); } catch (_) { return null; } },
  set(k, v) { try { localStorage.setItem('sblogic_' + k, v); } catch (_) { /* not kept */ } }
};

/* ---------- small things ---------- */

const now = () => Math.floor(Date.now() / 1000);
const when = (t) => (t ? new Date(t * 1000).toLocaleString(LOCALE, { dateStyle: 'medium', timeStyle: 'medium' }) : '');
function span(sec) {
  if (sec < 90) return `${Math.round(sec)} s`;
  if (sec < 5400) return `${Math.round(sec / 60)} min`;
  if (sec < 2 * 86400) return `${Math.round(sec / 3600)} h`;
  return `${Math.round(sec / 86400)} days`;
}
const badge = (cls, text, title) => `<span class="badge ${cls}"${title ? ` title="${esc(title)}"` : ''}>${esc(text)}</span>`;
const num = (v) => String(Math.round(v * 100) / 100);
const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
const unhex = (text) => Uint8Array.from(text.match(/../g) || [], (h) => parseInt(h, 16));
const utf8 = (text) => new TextEncoder().encode(text);
const minutes = (hhmm) => { const m = /^(\d{1,2}):(\d{2})$/.exec(hhmm || ''); return m && +m[1] < 24 && +m[2] < 60 ? +m[1] * 60 + +m[2] : -1; };
const hhmm = (m) => `${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
function daysText(mask) {
  if (!mask || mask === EVERY_DAY) return '';
  if (mask === 62) return 'Mon to Fri';
  if (mask === 65) return 'Sat and Sun';
  return DAY_ORDER.filter((i) => (mask >> i) & 1).map((i) => DAY_NAMES[i]).join(', ');
}
// One end of a rule's hours in words: a time, or sunrise / sunset with minutes
// before or after. sun: what the board says about today ({ sunrise, sunset } in minutes)
function edgeText(hours, side, sun) {
  const kind = hours[side + '_sun'], off = hours[side + '_off'] || 0;
  if (!kind) return hours[side];
  const at = sun ? sun[SUN[kind]] : null;
  return `${off ? `${Math.abs(off)} min ${off < 0 ? 'before' : 'after'} ` : ''}${SUN[kind]}${at == null ? '' : ` (${hhmm((((at + off) % 1440) + 1440) % 1440)} today)`}`;
}
// What a rule switches: its first device and, if it has one, a second
const parts = (rule) => [{ device: rule.device, then: rule.then, after: rule.after }].concat(Array.isArray(rule.more) ? rule.more.filter(isObject).slice(0, 1) : []);
// What only a firmware from v1.6.0 on understands
const needsNew = (rule) => (!!rule.days && rule.days !== EVERY_DAY) || (!!rule.hours && !!(rule.hours.from_sun || rule.hours.to_sun));
// A name as one word for the rules text, at most as long as the board keeps
function word(name) {
  let text = String(name || '').trim();
  while (utf8(text).length > LIMITS.name) text = text.slice(0, -1);
  return encodeURIComponent(text || '-');
}

function zone() {
  if (cfg.tz) return { tz: cfg.tz, from: 'set by hand' };
  let name = '';
  try { name = Intl.DateTimeFormat().resolvedOptions().timeZone || ''; } catch (_) { /* then by the offset */ }
  if (ZONES[name]) return { tz: ZONES[name], from: name };
  // not in the list: the offset of today, without daylight saving
  const east = -new Date().getTimezoneOffset(), a = Math.abs(east), h = Math.floor(a / 60), m = a % 60;
  const label = `${east < 0 ? '-' : '+'}${String(h).padStart(2, '0')}${m ? String(m).padStart(2, '0') : ''}`;
  return { tz: `<${label}>${east < 0 ? '' : '-'}${h}${m ? ':' + String(m).padStart(2, '0') : ''}`, from: name, fixed: true };
}

/* ---------- messages ---------- */

let noteTimer = 0;
function note(text, bad) {
  clearTimeout(noteTimer);
  // "no access" is what the box says once the window's access has run out
  if (bad && text) text = text.replace(/: no access$/, ': ' + RAN_OUT);
  $('note').textContent = text || '';
  $('note').hidden = !text;
  $('note').classList.toggle('bad', !!bad);
  if (text && !bad) noteTimer = setTimeout(() => note(''), 20000);
}
function busy(text, fraction) {
  $('busy').hidden = !text;
  $('busy').innerHTML = text ? `<span>${esc(text)}</span>${fraction == null ? '' : `<progress value="${fraction}" max="1"></progress>`}` : '';
}

/* ---------- one dialog for everything ---------- */

const dlg = $('dlg');
let dlgState = null;

// buttons: [{ label, value, primary, danger }]; value null closes without an answer.
// check(value, fields) may return a text: it is shown and the dialog stays open.
// An element with data-when="field=value" shows only while that field has that value.
function openDialog({ title, html, buttons, wide, check }) {
  return new Promise((resolve) => {
    $('dlg-title').textContent = title;
    $('dlg-body').innerHTML = html;
    $('dlg-error').hidden = true;
    dlg.classList.toggle('wide', !!wide);
    $('dlg-actions').innerHTML = (buttons || []).map((b, i) => `<button type="button" data-i="${i}" class="${b.primary ? 'primary' : ''}${b.danger ? ' danger' : ''}">${esc(b.label)}</button>`).join('');
    dlgState = { buttons: buttons || [], resolve, check };
    dialogShow();
    if (!dlg.open) dlg.showModal();
    const first = $('dlg-body').querySelector('input:not([type=hidden]):not([type=checkbox]), textarea, select') || $('dlg-actions').querySelector('.primary') || $('dlg-actions').querySelector('button');
    if (first) first.focus({ preventScroll: true });
    dlg.scrollTop = 0;
  });
}
function dialogFields() {
  const f = {};
  $('dlg-body').querySelectorAll('[name]').forEach((el) => { f[el.name] = el.type === 'checkbox' ? el.checked : el.value; });
  return f;
}
function dialogShow() {
  const f = dialogFields();
  $('dlg-body').querySelectorAll('[data-when]').forEach((el) => {
    const m = /^(\w+)(!?=)(.*)$/.exec(el.dataset.when);
    el.hidden = (String(f[m[1]]) === m[3]) === (m[2] === '!=');
  });
}
function dialogError(text) { $('dlg-error').textContent = text; $('dlg-error').hidden = !text; }
function endDialog(answer) {
  const s = dlgState;
  dlgState = null;
  if (dlg.open) dlg.close();
  if (s) s.resolve(answer);
}
async function dialogAnswer(value) {
  const s = dlgState;
  if (!s) return;
  if (value == null) { endDialog(null); return; }
  const fields = dialogFields();
  if (s.check) {
    dialogError('');
    let wrong;
    try { wrong = await s.check(value, fields); } catch (e) { wrong = e.message; }
    if (dlgState !== s) return;
    if (wrong) { dialogError(wrong); return; }
  }
  endDialog({ value, fields });
}
$('dlg-actions').addEventListener('click', (e) => { const b = e.target.closest('button[data-i]'); if (b && dlgState) dialogAnswer(dlgState.buttons[+b.dataset.i].value); });
$('dlg-body').addEventListener('change', dialogShow);
$('dlg-form').addEventListener('submit', (e) => {       // Enter in a field: the main button
  e.preventDefault();
  const main = dlgState && (dlgState.buttons.find((b) => b.primary) || dlgState.buttons.find((b) => b.value != null));
  if (main) dialogAnswer(main.value);
});
dlg.addEventListener('cancel', (e) => { e.preventDefault(); dialogAnswer(null); });   // Esc

const confirmDialog = (title, html, label, danger) => openDialog({ title, html, buttons: [{ label: 'Cancel', value: null }, { label, value: 'ok', primary: !danger, danger }] }).then((r) => !!r);
const tell = (title, html, wide) => openDialog({ title, html, wide, buttons: [{ label: 'Close', value: null, primary: true }] });

/* ---------- the files on the box ---------- */

const missing = (e) => /^not found/.test(e.message);
async function readJson(dir, name) {
  try { return JSON.parse(await (await FS.open(root, dir, name)).text()); } catch (e) { if (missing(e)) return null; throw e; }
}
async function writeJson(name, value) {
  await FS.mkdir(root, '', DIR).catch(() => {});                 // there already: fine
  const f = await FS.open(root, DIR, name, { write: true, create: true });
  await f.save(new Blob([JSON.stringify(value, null, 1)], { type: 'application/json' }));
}
const isObject = (v) => !!v && typeof v === 'object' && !Array.isArray(v);
function normal(j) {
  j = isObject(j) ? j : {};
  const rooms = {};
  Object.entries(isObject(j.rooms) ? j.rooms : {}).forEach(([room, r]) => {
    if (ROOM_RE.test(room) && isObject(r)) rooms[room] = { paused: !!r.paused, rules: Array.isArray(r.rules) ? r.rules.filter(isObject) : [], sent: isObject(r.sent) ? r.sent : null };
  });
  const place = isObject(j.place) && Number.isFinite(j.place.lat) && Number.isFinite(j.place.lon) ? { lat: j.place.lat, lon: j.place.lon } : null;
  return { format: 1, tz: typeof j.tz === 'string' ? j.tz : '', place, boards: isObject(j.boards) ? j.boards : {},
    devices: Array.isArray(j.devices) ? j.devices.filter(isObject) : [], rooms };
}
// Every change reads the file again first: the app may be open in another window.
async function change(fn) {
  const fresh = normal(await readJson(DIR, FILE));
  const result = fn(fresh);
  await writeJson(FILE, fresh);
  cfg = fresh;
  return result;
}
const roomOf = (c, room) => (c.rooms[room] = c.rooms[room] || { paused: false, rules: [], sent: null });

async function loadTuya() {
  tuyaProblem = '';
  try {
    const j = await readJson(DIR, TUYA_FILE);
    tuyaPulse = (Array.isArray(j) ? j : (j && Array.isArray(j.devices) ? j.devices : [])).filter(isObject);
    if (!j) tuyaProblem = 'The TuyaPulse app has no devices yet.';
  } catch (e) {
    tuyaPulse = [];
    tuyaProblem = 'The devices of the TuyaPulse app could not be read: ' + e.message;
  }
}
async function loadAll() {
  cfg = normal(await readJson(DIR, FILE));
  await loadTuya();
  try {
    const store = await readJson('firmwarestore', 'store.json');      // the Firmware Store knows where the boards are
    Object.entries((store && isObject(store.sensors) && store.sensors) || {}).forEach(([room, s]) => { if (s && ADDR_RE.test(s.addr || '')) hints[room] = s.addr; });
  } catch (_) { /* then the boards are searched for */ }
  try { log = (await readJson(DIR, LOG_FILE)) || []; } catch (_) { log = []; }
  if (!Array.isArray(log)) log = [];
  logKeys = new Set(log.map((e) => `${e.room}|${e.boot}|${e.n}`));
}

/* ---------- the Tuya devices ---------- */

// One list from two places: the TuyaPulse app's devices and the ones added here.
function devices() {
  const list = [];
  const add = (d, source) => {
    const id = String(d.devId || '').trim(), key = String(d.key || ''), ip = String(d.ip || '').trim(), proto = String(d.proto || '3.3');
    let why = '';
    if (!/^[A-Za-z0-9]{6,32}$/.test(id)) why = 'no device id';
    else if (!/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) why = 'no address';
    else if (utf8(key).length !== 16) why = 'the local key must have 16 characters';
    else if (proto !== '3.3' && proto !== '3.4') why = `protocol ${proto} is not supported by the boards (3.3 and 3.4 are)`;
    if (id && list.some((o) => o.id === id)) return;               // TuyaPulse's entry wins
    list.push({ id, name: String(d.name || id || 'device').trim(), place: String(d.room || ''), ip, key, proto, dp: String(parseInt(d.dp, 10) || 1), source, own: d.uid || '', why });
  };
  tuyaPulse.forEach((d) => add(d, 'tuyapulse'));
  cfg.devices.forEach((d) => add(d, 'own'));
  return list;
}
const deviceBy = (id) => devices().find((d) => d.id === id) || null;
const onOff = (d, on) => `{"${d ? d.dp : 1}":${on ? 'true' : 'false'}}`;
// What a rule sets, in words
function actionText(dps, d) {
  if (dps === onOff(d, true)) return 'on';
  if (dps === onOff(d, false)) return 'off';
  return `set to ${dps}`;
}
// Data points as the board takes them: a flat JSON object, short, plain characters
function cleanDps(text) {
  let j;
  try { j = JSON.parse(text); } catch (_) { throw new Error('The data points are not JSON, like {"1":true}.'); }
  if (!isObject(j) || !Object.keys(j).length) throw new Error('The data points must be an object, like {"1":true}.');
  if (Object.values(j).some((v) => v !== null && typeof v === 'object')) throw new Error('A data point can be true, false, a number or a text.');
  const out = JSON.stringify(j);
  if (out.length > LIMITS.dps || /[^\x20-\x7e]/.test(out)) throw new Error(`The data points are too long or have special characters (at most ${LIMITS.dps} plain characters).`);
  return out;
}
const rulesUsing = (id) => Object.entries(cfg.rooms).flatMap(([room, r]) => r.rules.filter((x) => parts(x).some((p) => p.device === id)).map((x) => `${x.name} (${room})`));

/* ---------- the rules as the board reads them ---------- */

// Throws with a text for the user when the rules of a room cannot be sent as they are.
function rulesText(room, serial) {
  const r = cfg.rooms[room] || { rules: [], paused: false };
  const all = devices(), used = [];
  const lines = ['sensorfw-rules 1', `room ${room}`, `serial ${serial}`, `tz ${zone().tz}`, `paused ${r.paused ? 1 : 0}`], body = [];
  if (r.rules.length > LIMITS.rules) throw new Error(`A board holds at most ${LIMITS.rules} rules.`);
  const board = live[room] && live[room].rules;
  let sun = false;
  r.rules.forEach((rule) => {
    if (needsNew(rule) && board && !(board.format >= 2)) throw new Error(`Rule "${rule.name}" uses days of the week or sunrise / sunset: the board needs firmware v1.6.0 or newer for that (it runs ${(live[room].info || {}).version || 'an older one'}).`);
    const acts = parts(rule).map((p) => {
      const d = all.find((x) => x.id === p.device);
      if (!d) throw new Error(`Rule "${rule.name}": its device is not in the list of devices any more.`);
      if (d.why) throw new Error(`Rule "${rule.name}": ${d.name} cannot be used (${d.why}).`);
      if (!used.includes(d)) used.push(d);
      return { d, p };
    });
    const h = rule.hours;
    // an end of the hours at sunrise or sunset: the "sun" line says so, the time here is not used
    const from = !h ? -1 : h.from_sun ? 0 : minutes(h.from), to = !h ? -1 : h.to_sun ? 0 : minutes(h.to);
    body.push(['rule', rule.id, rule.enabled ? 1 : 0, rule.dry ? 1 : 0, rule.value, rule.op, num(rule.limit), num(rule.back), Math.round((rule.for_min || 0) * 60), from, to,
      Math.round((rule.min_on_min || 0) * 60), Math.round((rule.min_off_min || 0) * 60), word(rule.name)].join(' '));
    acts.forEach(({ d, p }) => {
      body.push(`then ${rule.id} ${used.indexOf(d)} ${p.then}`);
      if (p.after) body.push(`after ${rule.id} ${used.indexOf(d)} ${p.after}`);
    });
    if (rule.days && rule.days !== EVERY_DAY) body.push(`days ${rule.id} ${rule.days}`);
    if (h && (h.from_sun || h.to_sun)) {
      sun = true;
      body.push(`sun ${rule.id} ${h.from_sun || '-'} ${h.from_sun ? Math.round(h.from_off || 0) : 0} ${h.to_sun || '-'} ${h.to_sun ? Math.round(h.to_off || 0) : 0}`);
    }
  });
  if (sun) {
    if (!cfg.place) throw new Error('Rules with sunrise or sunset need the place of the house: set it in the settings (⚙).');
    lines.push(`place ${cfg.place.lat.toFixed(4)} ${cfg.place.lon.toFixed(4)}`);
  }
  if (used.length > LIMITS.devices) throw new Error(`The rules of one board can use at most ${LIMITS.devices} devices.`);
  used.forEach((d, i) => lines.push(`dev ${i} ${d.id} ${d.ip} ${d.proto} ${hex(utf8(d.key))} ${word(d.name)}`));
  const text = lines.concat(body).join('\n') + '\n';
  if (utf8(text).length > LIMITS.text) throw new Error('These rules are too long for a board.');
  return text;
}
// The same rules give the same digest whenever they are sent
const digestOf = (room) => fwSha256(utf8(rulesText(room, 0)));

// How the rules here and the rules on the board stand to each other
function stepOf(room) {
  const r = cfg.rooms[room] || { rules: [], sent: null }, l = live[room], board = l && l.rules;
  let digest;
  try { digest = digestOf(room); } catch (e) { return { state: 'bad', text: e.message }; }
  if (!board) return { state: 'unknown' };
  if (r.sent && r.sent.digest === digest && r.sent.serial === board.serial) return { state: 'ok' };
  if (!r.rules.length && !board.rules.length && !r.paused && !board.paused) return { state: 'none' };
  return { state: 'changed' };
}

/* ---------- the boards ---------- */

async function ask(addr, path, { method, body, ms } = {}) {
  const stop = new AbortController(), timer = setTimeout(() => stop.abort(), ms || 8000);
  try {
    const r = await fetch(`http://${addr}${path}`, { method: method || 'GET', body, signal: stop.signal, cache: 'no-store' });
    let j = null;
    try { j = await r.json(); } catch (_) { /* no JSON: the status says it */ }
    return { status: r.status, j };
  } catch (e) {
    throw new Error(e.name === 'AbortError' ? 'the board did not answer' : 'the board cannot be reached');
  } finally { clearTimeout(timer); }
}
async function fetchInfo(addr, ms) {
  const { j } = await ask(addr, '/info', { ms });
  // anything in the network can answer: take only what has the shape of a sensor's answer
  if (!j || j.app !== 'sensorfw' || typeof j.room !== 'string' || !ROOM_RE.test(j.room)) throw new Error('not a sensor board');
  return { room: j.room, version: String(j.version || '').slice(0, 40), chip: String(j.chip || '').slice(0, 20), key: typeof j.key === 'string' ? j.key : '',
    rules: typeof j.rules === 'number' ? j.rules : null, clock: j.clock === true };
}
const addrOf = (room) => (cfg.boards[room] && cfg.boards[room].addr) || hints[room] || '';
// A board serves one caller at a time and a browser sometimes opens a spare
// connection to it that the board waits on for a few seconds. So an answer can
// be late: it is asked for twice, and one missed round does not make a board
// that just answered "not answering".
async function poll(room) {
  const addr = addrOf(room);
  if (!addr) return;
  try {
    let info;
    try { info = await fetchInfo(addr, 6000); } catch (_) { info = await fetchInfo(addr, 6000); }
    if (info.room !== room) throw new Error(`this address now answers as ${info.room}`);
    let rules = null, events = null;
    if (info.rules != null) {
      const a = await ask(addr, '/rules');
      if (a.j && a.j.ok && Array.isArray(a.j.rules)) rules = a.j;
      const b = await ask(addr, '/rules/log');
      if (b.j && b.j.ok && Array.isArray(b.j.events)) events = b.j;
    }
    live[room] = { info, rules, at: now(), addr };
    if (events) takeEvents(room, events);
  } catch (e) {
    const old = live[room];
    if (old && old.info && old.addr === addr && now() - old.at < 90) return;
    live[room] = { info: null, error: e.message, addr };
  }
}
let logNews = false;
function takeEvents(room, answer) {
  const names = {};
  ((cfg.rooms[room] || {}).rules || []).forEach((r) => { names[r.id] = r.name; });
  answer.events.forEach((e) => {
    const key = `${room}|${answer.boot}|${e.n}`;
    if (logKeys.has(key)) return;
    logKeys.add(key);
    log.push({ t: e.time || 0, seen: now(), room, boot: answer.boot, n: e.n, rule: String(e.rule || ''), name: names[e.rule] || '', what: String(e.what || ''),
      value: typeof e.value === 'number' ? e.value : null, note: String(e.note || '').slice(0, 120) });
    logNews = true;
  });
}
async function keepLog() {
  if (!logNews) return;
  logNews = false;
  log = log.slice(-MAX_LOG);
  try { await writeJson(LOG_FILE, log); } catch (_) { logNews = true; /* next time */ }
}
async function pollAll() {
  await Promise.all(roomNames().map(poll));
  // an address taken from the Firmware Store's list that answered is kept here
  const news = roomNames().filter((r) => live[r] && live[r].info && !(cfg.boards[r] && cfg.boards[r].addr === live[r].addr));
  if (news.length) { try { await change((c) => news.forEach((r) => { c.boards[r] = { addr: live[r].addr }; })); } catch (e) { note('The settings on the box could not be written: ' + e.message, true); } }
  await keepLog();
  render();
}

async function readNas() {
  if (!NAS) return;
  try {
    const box = await NAS.list(), by = {}, order = [];
    box.series.slice().sort((a, b) => a.id - b.id).forEach((s) => {
      if (!ROOM_RE.test(s.device)) return;
      if (!by[s.device]) { by[s.device] = { time: 0, ids: {} }; order.push(s.device); }
      by[s.device].time = Math.max(by[s.device].time, s.time || 0);
      if (KINDS[s.name]) { by[s.device][s.name] = s.value; by[s.device].ids[s.name] = s.id; }
    });
    nas = by; nasOrder = order; nasNow = box.now || now();
  } catch (_) { /* then the list stays as it was */ }
}
const nasAge = (room) => (nas[room] && nas[room].time ? Math.max(0, (nasNow || now()) - nas[room].time) : Infinity);
// every sensor the box has values of, every board found, every room with rules
function roomNames() {
  const names = nasOrder.slice();
  Object.keys(cfg.boards).concat(Object.keys(hints), Object.keys(cfg.rooms).filter((r) => cfg.rooms[r].rules.length)).forEach((r) => { if (!names.includes(r)) names.push(r); });
  return names;
}

function network() {
  const ip4 = /^(\d{1,3}\.\d{1,3}\.\d{1,3})\.\d{1,3}$/;
  const fromBoard = Object.values(cfg.boards).map((s) => ip4.exec(s.addr || '')).find(Boolean);
  const fromBox = /^127\./.test(location.hostname) ? null : ip4.exec(location.hostname);
  return keep.get('net') || (fromBoard && fromBoard[1]) || (fromBox && fromBox[1]) || '';
}
// The box hands an app the values only, not the address of a board, so the app
// asks every address of the home network for /info once and keeps the answers.
async function scan(net) {
  const todo = Array.from({ length: 254 }, (_, i) => `${net}.${i + 1}`), found = [];
  let done = 0;
  scanning = true;
  $('find').disabled = true;
  const worker = async () => {
    while (todo.length) {
      const addr = todo.shift();
      try { found.push({ addr, info: await fetchInfo(addr, 1800) }); } catch (_) { /* nobody there, or not a sensor */ }
      busy(`Looking for the sensor boards in ${net}.x`, ++done / 254);
    }
  };
  try {
    await Promise.all(Array.from({ length: 48 }, worker));
    if (found.length) await change((c) => found.forEach(({ addr, info }) => { c.boards[info.room] = { addr }; }));
  } finally {
    scanning = false;
    scanned = Date.now();
    $('find').disabled = false;
    busy('');
  }
  return found;
}
const lostRooms = () => nasOrder.filter((r) => nasAge(r) < FRESH && !(live[r] && live[r].info));
async function autoFind() {
  if (scanning || working || location.protocol === 'https:') return;
  const lost = lostRooms(), key = lost.join(','), net = network();
  if (!lost.length || !NET_RE.test(net) || (key === scannedFor && Date.now() - scanned < RESCAN_MS)) return;
  scannedFor = key;
  try { await scan(net); await pollAll(); } catch (e) { note('The settings on the box could not be written: ' + e.message, true); }
}
async function findBoards() {
  let net = network();
  if (!NET_RE.test(net)) {
    const r = await openDialog({ title: 'Find boards', html: '<p>Which network are the sensors in? Give the first three numbers of their addresses.</p><label>Network<input name="net" placeholder="192.168.1" inputmode="decimal"></label>',
      buttons: [{ label: 'Cancel', value: null }, { label: 'Search', value: 'ok', primary: true }],
      check: (v, f) => (NET_RE.test(f.net.trim()) ? '' : 'Three numbers with dots, like 192.168.1') });
    if (!r) return;
    net = r.fields.net.trim();
    keep.set('net', net);
  }
  if (scanning) return;
  let found;
  try { found = await scan(net); } catch (e) { note('The settings on the box could not be written: ' + e.message, true); return; }
  note(found.length ? `${found.length} sensor board${found.length === 1 ? '' : 's'} answered: ${found.map((f) => f.info.room).sort().join(', ')}.`
    : `No sensor board answered in ${net}.x. This browser must be in the same network as the boards.`);
  await pollAll();
}

/* ---------- view ---------- */

function sentence(rule, room) {
  const k = KINDS[rule.value] || KINDS.temperature, sun = room && live[room] && live[room].rules;
  const acts = parts(rule).map((p) => { const d = deviceBy(p.device); return { p, d, name: d ? d.name : 'a device that is gone' }; });
  let s = `When the ${k.label} ${rule.op === 'above' ? 'goes above' : 'falls below'} ${num(rule.limit)} ${k.unit}`;
  if (rule.for_min) s += ` for ${num(rule.for_min)} min`;
  s += `: ${acts.map((a) => `${a.name} ${actionText(a.p.then, a.d)}`).join(', ')}. `;
  s += `${acts.filter((a) => a.p.after).map((a) => `${a.name} ${actionText(a.p.after, a.d)}`).join(', ') || 'Ends'} when it is back ${rule.op === 'above' ? 'below' : 'above'} ${num(rule.back)} ${k.unit}`;
  s += rule.hours ? `, or at ${edgeText(rule.hours, 'to', sun)}. Only between ${edgeText(rule.hours, 'from', sun)} and ${edgeText(rule.hours, 'to', sun)}.` : '.';
  if (daysText(rule.days)) s += ` Only on ${daysText(rule.days)}.`;
  return s;
}
// A hold as the board reports it, in words: "held on, 43 min left"
function holdText(rule, onBoard) {
  const first = parts(rule)[0], d = deviceBy(first.device), what = actionText(onBoard.hold === 'then' ? first.then : first.after, d);
  return `held ${what === 'on' || what === 'off' ? what : onBoard.hold === 'then' ? 'as at its start' : 'as at its end'}, ${span(onBoard.hold_left)} left`;
}
function ruleState(rule, onBoard, step) {
  if (!rule.enabled) return badge('', 'switched off');
  if (!onBoard) return badge('warn', step.state === 'unknown' ? 'board not asked yet' : 'not on the board yet');
  const k = KINDS[rule.value] || KINDS.temperature;
  const value = onBoard.now == null ? '' : `<span class="sub">now ${num(onBoard.now)} ${esc(k.unit)}</span>`;
  const since = onBoard.since == null ? '' : ` for ${span(onBoard.since)}`;
  let b;
  if (onBoard.failing) b = badge('err', 'device not reached', onBoard.note);
  else if (onBoard.state === 'active') b = badge('ok', 'active' + since);
  else if (onBoard.state === 'waiting') b = badge('info', 'waiting');
  else if (onBoard.state === 'outside its hours') b = badge('', 'outside its hours');
  else b = badge('warn', onBoard.state);
  const held = onBoard.hold ? ' ' + badge('warn', holdText(rule, onBoard), 'Held by hand from the app. Afterwards the rule decides again.') : '';
  return b + held + (rule.dry ? ' ' + badge('warn', 'dry run', 'It only writes into the log what it would switch.') : '') + value;
}
function roomPanel(room) {
  const r = cfg.rooms[room] || { rules: [], paused: false }, l = live[room] || {}, info = l.info, box = nas[room] || {};
  const step = stepOf(room), able = info && info.rules != null;
  const vals = Object.keys(KINDS).filter((k) => box[k] != null && k !== 'rssi').map((k) => `${num(box[k])} ${KINDS[k].unit}`).join(' · ');
  let board;
  if (!addrOf(room)) board = badge('warn', 'board not found', 'Press "Find boards".');
  else if (!info) board = badge('err', l.error ? 'board does not answer' : 'asking the board', l.error || '');
  else if (!able) board = badge('warn', info.chip === 'ESP8266' ? 'this board type cannot run rules' : 'needs firmware v1.5.0 or newer', `The board runs ${info.version}.`);
  else board = '';
  const stepBadge = !able ? '' : step.state === 'ok' ? badge('ok', 'on the board') : step.state === 'changed' ? badge('warn', 'changed: not on the board yet')
    : step.state === 'bad' ? badge('err', 'cannot be sent', step.text) : '';
  const clock = able && !info.clock && r.rules.some((x) => x.hours || needsNew(x)) ? badge('warn', 'the board has no clock yet', 'It gets the time from the internet. Rules with hours or days wait for it.') : '';
  const boardRules = (l.rules && l.rules.rules) || [];
  const rows = r.rules.map((rule) => {
    const onBoard = step.state === 'ok' ? boardRules.find((x) => x.id === rule.id) : null;
    return `<tr class="${rule.enabled ? '' : 'disabled'}"><td><strong>${esc(rule.name)}</strong><span class="rule-text">${esc(sentence(rule, room))}</span></td>
      <td>${ruleState(rule, onBoard, step)}</td><td class="last">${esc((onBoard && onBoard.note) || '')}</td>
      <td class="acts"><div>
        <button class="small" data-act="toggle" data-room="${esc(room)}" data-id="${esc(rule.id)}">${rule.enabled ? 'Switch off' : 'Switch on'}</button>
        <button class="small" data-act="hold" data-room="${esc(room)}" data-id="${esc(rule.id)}" title="Keep its devices on or off for a while, whatever the value is">Hold</button>
        <button class="small" data-act="try" data-room="${esc(room)}" data-id="${esc(rule.id)}">Try</button>
        <button class="small" data-act="edit" data-room="${esc(room)}" data-id="${esc(rule.id)}">Edit</button>
        <button class="small danger" data-act="delete" data-room="${esc(room)}" data-id="${esc(rule.id)}">Delete</button>
      </div></td></tr>`;
  }).join('');
  const sendable = able && (step.state === 'changed' || (step.state === 'bad'));
  return `<div class="panel room${info ? '' : ' off'}">
    <div class="row">
      <h2><span class="dot ${info ? 'on' : 'off'}"></span>${esc(room)}</h2>
      <span class="vals">${esc(vals)}</span>
      ${board} ${stepBadge} ${r.paused ? badge('warn', 'paused', 'The rules are checked, but nothing is switched.') : ''} ${clock}
      <div class="acts">
        <button data-act="add" data-room="${esc(room)}">Add a rule</button>
        ${r.rules.length ? `<button data-act="pause" data-room="${esc(room)}">${r.paused ? 'Resume' : 'Pause'}</button>` : ''}
        <button data-act="send" data-room="${esc(room)}" class="${sendable ? 'primary' : ''}" ${able ? '' : 'disabled'}>Send to board</button>
      </div>
    </div>
    ${r.rules.length ? `<div class="scroll"><table><thead><tr><th>Rule</th><th>State</th><th>Last at the device</th><th></th></tr></thead><tbody>${rows}</tbody></table></div>` : ''}
    ${step.state === 'bad' ? `<p class="hint error">${esc(step.text)}</p>` : ''}
  </div>`;
}
function showRules() {
  const names = roomNames();
  $('rooms').innerHTML = names.length ? names.map(roomPanel).join('')
    : `<div class="panel"><p>${NAS ? 'The box has no sensor values yet. A room appears here as soon as its board sends values to the MQTT broker of the box.' : 'Open this app from ShareOS.'}</p></div>`;
  const all = names.flatMap((n) => (cfg.rooms[n] || { rules: [] }).rules.map((r) => [n, r]));
  const active = names.reduce((sum, n) => sum + ((live[n] && live[n].rules && live[n].rules.rules.filter((r) => r.active).length) || 0), 0);
  const changed = names.filter((n) => live[n] && live[n].info && live[n].info.rules != null && ['changed', 'bad'].includes(stepOf(n).state)).length;
  $('chips').innerHTML = (all.length ? badge('', `${all.length} rule${all.length === 1 ? '' : 's'}`) : '') + (active ? badge('ok', `${active} active`) : '')
    + (changed ? badge('warn', `${changed} sensor${changed === 1 ? '' : 's'} to send`) : '');
}
function showDevices() {
  const list = devices();
  $('device-rows').innerHTML = list.length ? list.map((d) => {
    const used = rulesUsing(d.id), st = deviceState[d.id];
    const state = !st ? '' : st.error ? `<span class="error">${esc(st.error)}</span>` : `<div class="dps">${Object.entries(st.dps || {}).map(([k, v]) => `<span>${esc(k)}: ${esc(JSON.stringify(v))}</span>`).join('')}</div>`;
    return `<tr><td><strong>${esc(d.name)}</strong><span class="sub">${esc([d.place, d.source === 'own' ? 'added here' : 'from TuyaPulse'].filter(Boolean).join(' · '))}</span></td>
      <td class="mono">${esc(d.ip)}</td><td>${d.why ? badge('warn', 'cannot be used', d.why) : esc(d.proto)}</td><td>data point ${esc(d.dp)}</td>
      <td>${used.length ? esc(used.join(', ')) : '<span class="sub">no rule</span>'}</td><td>${state}</td>
      <td class="acts"><div>${TUYA && !d.why ? `<button class="small" data-act="read" data-id="${esc(d.id)}">Read state</button>` : ''}
      ${d.source === 'own' ? `<button class="small" data-act="edit" data-id="${esc(d.id)}">Edit</button><button class="small danger" data-act="delete" data-id="${esc(d.id)}">Delete</button>` : ''}</div></td></tr>`;
  }).join('') : `<tr class="empty"><td colspan="7">No Tuya device yet. Add your devices in the TuyaPulse app, or add one here by hand.</td></tr>`;
  $('device-hint').textContent = `${tuyaProblem ? tuyaProblem + ' ' : ''}The devices come from the TuyaPulse app (its list in the personal folder of the box). A board reaches a device by its address, so give the devices fixed addresses in the router. "Read state" asks the device through the box and shows its data points: the switch of a plug is usually data point 1.`;
}
function showLog() {
  const names = [...new Set(log.map((e) => e.room))].sort(), chosen = $('log-filter').value;
  $('log-filter').innerHTML = '<option value="">every sensor</option>' + names.map((n) => `<option${n === chosen ? ' selected' : ''}>${esc(n)}</option>`).join('');
  const list = log.filter((e) => !chosen || e.room === chosen).slice(-SHOWN_LOG).reverse();
  $('log-rows').innerHTML = list.length ? list.map((e) => {
    const k = KINDS[(((cfg.rooms[e.room] || {}).rules || []).find((r) => r.id === e.rule) || {}).value];
    return `<tr><td class="nowrap">${e.t ? esc(when(e.t)) : `${esc(when(e.seen))}<span class="sub">read then; the board had no clock</span>`}</td><td>${esc(e.room)}</td>
      <td>${esc(e.name || e.rule)}</td><td>${badge(e.what === 'failed' ? 'err' : e.what === 'would' ? 'warn' : ['started', 'set'].includes(e.what) ? 'ok' : '', EVENTS[e.what] || e.what)}</td>
      <td class="n">${e.value == null ? '' : esc(num(e.value) + (k ? ' ' + k.unit : ''))}</td><td class="last">${esc(e.note)}</td></tr>`;
  }).join('') : '<tr class="empty"><td colspan="6">Nothing yet. A board reports here when a rule starts or ends and what it did at the device.</td></tr>';
  $('log-hint').textContent = `A board keeps its last 32 events in memory until it restarts; the app collects them here whenever it is open (the newest ${SHOWN_LOG} are listed, ${MAX_LOG} kept).`;
}
function render() {
  $('tabs').querySelectorAll('button').forEach((b) => b.setAttribute('aria-pressed', b.dataset.tab === tab ? 'true' : 'false'));
  TABS.forEach((t) => { $('tab-' + t).hidden = t !== tab; });
  showRules();
  if (tab === 'timeline') showTimeline();
  if (tab === 'devices') showDevices();
  if (tab === 'log') showLog();
}

/* ---------- timeline: the values of a sensor and when its rules were active ---------- */

const TL_SPAN = { day: 86400, week: 7 * 86400 };
// the sensors worth a timeline: those with rules first
const tlRooms = () => { const names = roomNames(); return names.filter((r) => (cfg.rooms[r] || { rules: [] }).rules.length).concat(names.filter((r) => !(cfg.rooms[r] || { rules: [] }).rules.length)); };
// the values to draw: those the rules of the room watch, else the temperature
function tlKinds(room) {
  const kinds = [...new Set(((cfg.rooms[room] || {}).rules || []).map((r) => r.value).filter((k) => KINDS[k]))];
  return kinds.length ? kinds : ['temperature'];
}
async function loadTimeline(force) {
  if (!tlRooms().includes(tl.room)) tl.room = tlRooms()[0] || '';
  const room = tl.room, kinds = tlKinds(room), key = `${room}|${tl.range}|${kinds.join(',')}`;
  if (!room || !NAS) { showTimeline(); return; }
  if (!force && key === tl.key && Date.now() - tl.at < 55000) { showTimeline(); return; }
  const ids = (nas[room] && nas[room].ids) || {}, wanted = kinds.filter((k) => ids[k] != null);
  const to = now() + 1, from = to - TL_SPAN[tl.range];
  if (key !== tl.key) { tl.data = null; tl.problem = ''; tl.key = key; showTimeline(); }
  tl.at = Date.now();
  try {
    const series = {};
    if (wanted.length) {
      const r = await NAS.data(wanted.map((k) => ids[k]), from, to);
      // every point as [time, value]: a mean comes as [time, mean, lowest, highest]
      wanted.forEach((k) => { series[k] = ((r.series || {})[ids[k]] || []).map((p) => [p[0], p[1]]); });
    }
    if (key !== tl.key) return;                    // another sensor was chosen meanwhile
    tl.data = { from, to, series };
    tl.problem = '';
  } catch (e) {
    if (key !== tl.key) return;
    tl.problem = 'The values could not be read from the box: ' + e.message;
    tl.at = 0;
  }
  showTimeline();
}
// When a rule was active and when it was held, from what the boards reported.
// The log has gaps: a board keeps 32 events and the app collects them only
// while it is open, so a start or an end may be missing.
function tlPeriods(room, rule, from, to) {
  const events = log.filter((e) => e.room === room && e.rule === rule.id).map((e) => ({ ...e, at: e.t || e.seen })).sort((a, b) => a.at - b.at || a.n - b.n);
  const onBoard = ((live[room] && live[room].rules && live[room].rules.rules) || []).find((x) => x.id === rule.id);
  const active = [], holds = [], failed = [];
  let open = null, hold = null, last = null;
  events.forEach((e) => {
    if (e.what === 'started') {
      if (open == null) open = e.at;
    } else if (e.what === 'ended') {
      // without a start in the log: from the event before it, marked as a guess
      active.push(open != null ? { a: open, b: e.at } : { a: last == null ? from : last, b: e.at, guess: 'its start is not in the log' });
      open = null;
    } else if (e.what === 'hold') {
      const m = /^as at its (start|end) for (\d+) min/.exec(e.note);
      if (hold) { holds.push({ a: hold.a, b: Math.min(hold.until, e.at), part: hold.part }); hold = null; }
      if (m) hold = { a: e.at, until: e.at + m[2] * 60, part: m[1] === 'start' ? 'then' : 'after' };
    } else if (e.what === 'failed') {
      failed.push(e.at);
    }
    last = e.at;
  });
  if (open != null) active.push(onBoard && onBoard.active ? { a: open, b: to } : { a: open, b: Math.min(to, open + 60), guess: 'its end is not in the log' });
  if (hold) holds.push({ a: hold.a, b: Math.min(hold.until, to), part: hold.part });
  const inside = (p) => p.b > from && p.a < to;
  return { active: active.filter(inside), holds: holds.filter(inside), failed: failed.filter((t) => t >= from && t <= to) };
}
function tlTicks(lo, hi, count) {
  const raw = (hi - lo || 1) / count, mag = Math.pow(10, Math.floor(Math.log10(raw)));
  const step = [1, 2, 2.5, 5, 10].map((m) => m * mag).find((s) => s >= raw), ticks = [];
  for (let v = Math.floor(lo / step) * step; v <= hi + step * 0.999; v += step) ticks.push(+v.toFixed(10));
  return ticks;
}
function tlTimeTicks(from, to) {
  const ticks = [], d = new Date(from * 1000), week = to - from > 2 * 86400;
  d.setMinutes(0, 0, 0);
  if (week) d.setHours(0);
  for (;;) {
    if (week) d.setDate(d.getDate() + 1); else d.setHours(d.getHours() + 1);
    const t = d.getTime() / 1000;
    if (t >= to) break;
    if (week || d.getHours() % 3 === 0) ticks.push([t, week ? d.toLocaleDateString(LOCALE, { weekday: 'short', day: 'numeric' }) : d.toLocaleTimeString(LOCALE, { hour: '2-digit', minute: '2-digit' })]);
  }
  return ticks;
}
const tlClock = (t, week) => new Date(t * 1000).toLocaleString(LOCALE, week ? { weekday: 'short', hour: '2-digit', minute: '2-digit' } : { hour: '2-digit', minute: '2-digit' });
// One graph: the value as a line, the limits of the rules, and below it one
// lane per rule with the times it was active (and held, and failed)
function tlChart(room, kind, width) {
  const k = KINDS[kind], { from, to, series } = tl.data, pts = series[kind] || [], week = tl.range === 'week';
  const rules = ((cfg.rooms[room] || {}).rules || []).filter((r) => r.value === kind);
  const L = 46, R = 12, TOP = 10, PLOT = 170, AXIS = 22, LANE = 30, W = Math.max(320, width), H = TOP + PLOT + AXIS + LANE * rules.length + 4;
  let lo = Infinity, hi = -Infinity;
  pts.forEach((p) => { lo = Math.min(lo, p[1]); hi = Math.max(hi, p[1]); });
  rules.forEach((r) => { lo = Math.min(lo, r.limit, r.back); hi = Math.max(hi, r.limit, r.back); });
  if (!Number.isFinite(lo)) { lo = 0; hi = 1; }
  if (lo === hi) { lo -= 1; hi += 1; }
  const ticks = tlTicks(lo, hi, 4);
  lo = ticks[0]; hi = ticks[ticks.length - 1];
  const x = (t) => L + (Math.min(to, Math.max(from, t)) - from) / (to - from) * (W - L - R), y = (v) => TOP + (hi - v) / (hi - lo) * PLOT;
  const f1 = (v) => v.toFixed(1);
  let out = '';
  const periods = rules.map((r) => tlPeriods(room, r, from, to));
  // active times behind the line
  periods.forEach((p) => p.active.forEach((a) => { out += `<rect class="tl-shade" x="${f1(x(a.a))}" y="${TOP}" width="${f1(Math.max(1, x(a.b) - x(a.a)))}" height="${PLOT}"/>`; }));
  ticks.forEach((t) => { out += `<line class="tl-grid" x1="${L}" x2="${W - R}" y1="${f1(y(t))}" y2="${f1(y(t))}"/><text class="tl-text" x="${L - 6}" y="${f1(y(t) + 4)}" text-anchor="end">${esc(num(t))}</text>`; });
  tlTimeTicks(from, to).forEach(([t, label]) => { if (x(t) > L + 14 && x(t) < W - R - 14) out += `<line class="tl-grid" x1="${f1(x(t))}" x2="${f1(x(t))}" y1="${TOP + PLOT}" y2="${TOP + PLOT + 4}"/><text class="tl-text" x="${f1(x(t))}" y="${TOP + PLOT + 16}" text-anchor="middle">${esc(label)}</text>`; });
  // where the rules start (a full line) and end (a dashed one)
  rules.forEach((r) => {
    out += `<line class="tl-limit" x1="${L}" x2="${W - R}" y1="${f1(y(r.limit))}" y2="${f1(y(r.limit))}"><title>${esc(`${r.name}: starts ${r.op} ${num(r.limit)} ${k.unit}`)}</title></line>`;
    if (r.back !== r.limit) out += `<line class="tl-limit back" x1="${L}" x2="${W - R}" y1="${f1(y(r.back))}" y2="${f1(y(r.back))}"><title>${esc(`${r.name}: ends at ${num(r.back)} ${k.unit}`)}</title></line>`;
  });
  // the value; a sensor that was silent leaves a gap
  const gaps = pts.slice(1).map((p, i) => p[0] - pts[i][0]).sort((a, b) => a - b), most = Math.max(900, 4 * (gaps[gaps.length >> 1] || 0));
  let run = [];
  const flush = () => { if (run.length > 1) out += `<polyline class="tl-line" points="${run.join(' ')}"/>`; else if (run.length) out += `<circle class="tl-dot" cx="${run[0].split(',')[0]}" cy="${run[0].split(',')[1]}" r="2"/>`; run = []; };
  pts.forEach((p, i) => { if (i && p[0] - pts[i - 1][0] > most) flush(); run.push(`${f1(x(p[0]))},${f1(y(p[1]))}`); });
  flush();
  if (!pts.length) out += `<text class="tl-text" x="${(L + W - R) / 2}" y="${TOP + PLOT / 2}" text-anchor="middle">The box has no ${esc(k.label)} of this sensor for this time.</text>`;
  // one lane per rule
  rules.forEach((r, i) => {
    const top = TOP + PLOT + AXIS + LANE * i, p = periods[i], bar = top + 15;
    out += `<text class="tl-text name" x="${L}" y="${top + 11}">${esc(r.name)}${r.enabled ? '' : ' (switched off)'}</text><rect class="tl-lane" x="${L}" y="${bar}" width="${W - L - R}" height="10" rx="2"/>`;
    p.active.forEach((a) => { out += `<rect class="tl-on${a.guess ? ' guess' : ''}" x="${f1(x(a.a))}" y="${bar}" width="${f1(Math.max(2, x(a.b) - x(a.a)))}" height="10" rx="2"><title>${esc(`active ${tlClock(a.a, week)} – ${tlClock(a.b, week)} (${span(a.b - a.a)})${a.guess ? ': ' + a.guess : ''}`)}</title></rect>`; });
    p.holds.forEach((a) => { out += `<rect class="tl-hold" x="${f1(x(a.a))}" y="${bar + 6}" width="${f1(Math.max(2, x(a.b) - x(a.a)))}" height="4"><title>${esc(`held by hand as at its ${a.part === 'then' ? 'start' : 'end'}, ${tlClock(a.a, week)} – ${tlClock(a.b, week)}`)}</title></rect>`; });
    p.failed.forEach((t) => { out += `<line class="tl-fail" x1="${f1(x(t))}" x2="${f1(x(t))}" y1="${bar - 3}" y2="${bar + 13}"><title>${esc(`device not reached at ${tlClock(t, week)}`)}</title></line>`; });
  });
  const total = periods.reduce((sum, p) => sum + p.active.filter((a) => !a.guess).reduce((s, a) => s + Math.min(a.b, to) - Math.max(a.a, from), 0), 0);
  return `<article class="tl-chart"><h3>${esc(k.label[0].toUpperCase() + k.label.slice(1))} (${esc(k.unit)})${rules.length ? ` <span class="sub">rules active for ${esc(span(total))} of this time</span>` : ''}</h3>
    <svg viewBox="0 0 ${W} ${H}" width="${W}" height="${H}" role="img" aria-label="${esc(`${k.label} of ${room} and when its rules were active`)}">${out}</svg></article>`;
}
function showTimeline() {
  const rooms = tlRooms();
  $('tl-room').innerHTML = rooms.map((r) => `<option${r === tl.room ? ' selected' : ''}>${esc(r)}</option>`).join('');
  $('tl-range').querySelectorAll('button').forEach((b) => b.setAttribute('aria-pressed', b.dataset.range === tl.range ? 'true' : 'false'));
  const box = $('tl-charts');
  if (!NAS) box.innerHTML = '<p>Open this app from ShareOS.</p>';
  else if (!rooms.length) box.innerHTML = '<p>The box has no sensor values yet.</p>';
  else if (tl.problem) box.innerHTML = `<p class="error">${esc(tl.problem)}</p>`;
  else if (!tl.data) box.innerHTML = '<p class="sub">loading …</p>';
  else box.innerHTML = tlKinds(tl.room).map((k) => tlChart(tl.room, k, box.clientWidth)).join('');
  const rules = ((cfg.rooms[tl.room] || {}).rules || []).length;
  $('tl-hint').innerHTML = `<span class="tl-key on"></span>rule active <span class="tl-key hold"></span>held by hand <span class="tl-key fail"></span>device not reached <span class="tl-key limit"></span>where a rule starts, dashed: where it ends.
    ${rules ? '' : 'This sensor has no rules yet. '}The values are the ones the box stores. The times a rule was active come from the log, which the app fills only while it is open (a board keeps its last 32 events): after a long time without the app, a bar may be missing or marked as a guess.`;
}

/* ---------- editing a rule ---------- */

const newId = () => 'r' + Array.from(crypto.getRandomValues(new Uint8Array(4)), (b) => b.toString(36).padStart(2, '0')).join('').slice(0, 7);

async function editRule(room, id) {
  const list = devices().filter((d) => !d.why);
  if (!list.length) { await tell('No device yet', '<p>A rule needs a Tuya device to switch. Add your devices in the <strong>TuyaPulse</strong> app first (name, address, device id, local key), or add one under <strong>Devices</strong> here.</p>'); return; }
  const old = id ? cfg.rooms[room].rules.find((r) => r.id === id) : null;
  if (!old && (cfg.rooms[room] || { rules: [] }).rules.length >= LIMITS.rules) { await tell('No more room', `<p>A board holds at most ${LIMITS.rules} rules.</p>`); return; }
  const r = old || { name: '', enabled: true, dry: false, value: 'temperature', op: 'above', limit: 26, back: 24, for_min: 0, hours: null, device: list[0].id, then: '', after: '', min_on_min: 0, min_off_min: 0 };
  const opt = (value, label, chosen) => `<option value="${esc(value)}"${value === chosen ? ' selected' : ''}>${esc(label)}</option>`;
  const box = nas[room] || {}, h = r.hours || {}, mask = r.days || EVERY_DAY;
  // The fields of one device: the first (n '') must be chosen, the second (n '2') may be "none"
  const deviceFields = (n, p) => {
    const d = p && list.find((x) => x.id === p.device), known = !!(old && p);
    const kindOf = (dps, fallback) => (!known ? fallback : !dps ? 'none' : dps === onOff(d, true) ? 'on' : dps === onOff(d, false) ? 'off' : 'custom');
    const thenKind = kindOf(p && p.then, 'on'), afterKind = kindOf(p && p.after, 'off');
    const chosen = d ? d.id : n ? '' : list[0].id;
    const fields = `<div class="pairs">
        <label>When the rule starts<select name="then_kind${n}">${opt('on', 'switch it on', thenKind)}${opt('off', 'switch it off', thenKind)}${opt('custom', 'set data points…', thenKind)}</select></label>
        <label>When the rule ends<select name="after_kind${n}">${opt('off', 'switch it off', afterKind)}${opt('on', 'switch it on', afterKind)}${opt('none', 'leave it as it is', afterKind)}${opt('custom', 'set data points…', afterKind)}</select></label>
      </div>
      <label data-when="then_kind${n}=custom">Data points at the start, as JSON<input name="then${n}" class="mono" value="${esc(thenKind === 'custom' ? p.then : '{"1":true}')}"></label>
      <label data-when="after_kind${n}=custom">Data points at the end, as JSON<input name="after${n}" class="mono" value="${esc(afterKind === 'custom' ? p.after : '{"1":false}')}"></label>`;
    return `<label>${n ? 'Second device' : 'Device'}<select name="device${n}">${n ? opt('', 'none', chosen) : ''}${list.map((x) => opt(x.id, `${x.name}${x.place ? ` (${x.place})` : ''}`, chosen)).join('')}</select></label>
      ${n ? `<div class="group" data-when="device${n}!=">${fields}</div>` : fields}`;
  };
  // One end of the hours: a time of the day, or sunrise / sunset with minutes
  const edgeFields = (side, label, time) => {
    const kind = h[side + '_sun'] || 'clock';
    return `<div class="pairs">
        <label>${label}<select name="${side}_kind">${opt('clock', 'at a time', kind)}${opt('rise', 'at sunrise', kind)}${opt('set', 'at sunset', kind)}</select></label>
        <label data-when="${side}_kind=clock">Time<input name="${side}" type="time" value="${esc(h[side] || time)}"></label>
        <label data-when="${side}_kind!=clock">Minutes after it (before: a minus)<input name="${side}_off" type="number" min="-720" max="720" step="1" value="${esc(h[side + '_off'] || 0)}"></label>
      </div>`;
  };
  const html = `
    <label>Name<input name="name" maxlength="40" value="${esc(r.name)}" placeholder="Fan when it is warm"></label>
    <fieldset><legend>When</legend>
      <div class="pairs">
        <label>Value of ${esc(room)}<select name="value">${Object.entries(KINDS).map(([k, v]) => opt(k, `${v.label} (${v.unit})${box[k] != null ? ` – now ${num(box[k])}` : ''}`, r.value)).join('')}</select></label>
        <label>Starts when it<select name="op">${opt('above', 'goes above', r.op)}${opt('below', 'falls below', r.op)}</select></label>
        <label>this limit<input name="limit" type="number" step="any" value="${esc(r.limit)}"></label>
      </div>
      <div class="pairs">
        <label>Ends when it is back at<input name="back" type="number" step="any" value="${esc(r.back)}"></label>
        <label>Must stay past the limit for (minutes)<input name="for_min" type="number" min="0" max="1440" step="any" value="${esc(r.for_min || 0)}"></label>
      </div>
      <label class="check"><input type="checkbox" name="hours"${r.hours ? ' checked' : ''}> Only at certain hours of the day</label>
      <div class="group" data-when="hours=true">
        ${edgeFields('from', 'From', '17:00')}
        ${edgeFields('to', 'To (the rule also ends then)', '05:00')}
      </div>
      <div class="days" role="group" aria-label="Days of the week"><span>Only on</span>
        ${DAY_ORDER.map((i) => `<label class="check"><input type="checkbox" name="day${i}"${(mask >> i) & 1 ? ' checked' : ''}> ${DAY_NAMES[i]}</label>`).join('')}
      </div>
    </fieldset>
    <fieldset><legend>Then</legend>
      ${deviceFields('', { device: r.device, then: r.then, after: r.after })}
      ${deviceFields('2', parts(r)[1] || null)}
    </fieldset>
    <fieldset><legend>Not too often</legend>
      <div class="pairs">
        <label>Stays on at least (minutes)<input name="min_on_min" type="number" min="0" max="1440" step="any" value="${esc(r.min_on_min || 0)}"></label>
        <label>Stays off at least (minutes)<input name="min_off_min" type="number" min="0" max="1440" step="any" value="${esc(r.min_off_min || 0)}"></label>
      </div>
    </fieldset>
    <label class="check"><input type="checkbox" name="dry"${r.dry ? ' checked' : ''}> Dry run: only write into the log what it would switch</label>
    <label class="check"><input type="checkbox" name="enabled"${r.enabled ? ' checked' : ''}> Switched on</label>`;
  let made = null;
  const check = (v, f) => {
    const name = f.name.trim(), limit = parseFloat(f.limit), back = parseFloat(f.back), k = KINDS[f.value];
    const part = (x) => { const n = parseFloat(x || '0'); return Number.isFinite(n) && n >= 0 && n <= 1440 ? n : NaN; };
    const d = list.find((x) => x.id === f.device), d2 = f.device2 ? list.find((x) => x.id === f.device2) : null;
    if (!name) return 'Give the rule a name.';
    if (!k || !Number.isFinite(limit) || !Number.isFinite(back)) return 'The limit and the value it ends at must be numbers.';
    if (f.op === 'above' ? back > limit : back < limit) return f.op === 'above' ? 'A rule that starts above its limit must end at or below it.' : 'A rule that starts below its limit must end at or above it.';
    const forMin = part(f.for_min), minOn = part(f.min_on_min), minOff = part(f.min_off_min);
    if ([forMin, minOn, minOff].some(Number.isNaN)) return 'The minutes must be between 0 and 1440.';
    let hours = null;
    if (f.hours) {
      hours = {};
      for (const side of ['from', 'to']) {
        const kind = f[side + '_kind'], off = Number(f[side + '_off'] || 0);
        if (kind === 'clock') {
          if (minutes(f[side]) < 0) return 'Give both times.';
        } else {
          if (!Number.isInteger(off) || off < -720 || off > 720) return 'The minutes before or after sunrise / sunset are a whole number from -720 to 720.';
          hours[side + '_sun'] = kind;
          hours[side + '_off'] = off;
        }
        // the time is kept too, so it is there again when the rule goes back to it
        hours[side] = minutes(f[side]) < 0 ? (side === 'from' ? '17:00' : '05:00') : f[side];
      }
      if (!hours.from_sun && !hours.to_sun && f.from === f.to) return 'The two times are the same.';
      if (hours.from_sun && hours.from_sun === hours.to_sun && hours.from_off === hours.to_off) return 'The hours begin and end at the same moment.';
    }
    const days = DAY_ORDER.reduce((sum, i) => sum + (f['day' + i] ? 1 << i : 0), 0);
    if (!days) return 'Choose at least one day of the week.';
    if (!d) return 'Choose a device.';
    if (f.device2 && !d2) return 'Choose the second device again.';
    if (d2 && d2.id === d.id) return 'The second device is the same as the first.';
    const dps = (dev, kind, text) => (kind === 'on' ? onOff(dev, true) : kind === 'off' ? onOff(dev, false) : kind === 'none' ? '' : cleanDps(text));
    made = { id: old ? old.id : newId(), name, enabled: f.enabled, dry: f.dry, value: f.value, op: f.op, limit, back, for_min: forMin, hours, device: d.id,
      then: dps(d, f.then_kind, f.then), after: dps(d, f.after_kind, f.after), min_on_min: minOn, min_off_min: minOff };
    if (days !== EVERY_DAY) made.days = days;
    if (d2) made.more = [{ device: d2.id, then: dps(d2, f.then_kind2, f.then2), after: dps(d2, f.after_kind2, f.after2) }];
    return '';
  };
  const answer = await openDialog({ title: old ? `Rule of ${room}` : `New rule for ${room}`, html, wide: true, check,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Save', value: 'ok', primary: true }] });
  if (!answer || !made) return;
  await save((c) => { const rules = roomOf(c, room).rules, i = rules.findIndex((x) => x.id === made.id); if (i >= 0) rules[i] = made; else rules.push(made); });
  if (live[room] && live[room].info && live[room].info.rules != null) note(`Saved. "Send to board" puts the rules of ${room} on its board.`);
}
async function save(fn) {
  try { await change(fn); } catch (e) { note('The rules could not be written to the box: ' + e.message, true); }
  render();
}
async function deleteRule(room, id) {
  const rule = cfg.rooms[room].rules.find((r) => r.id === id);
  if (!rule || !(await confirmDialog('Delete the rule', `<p>Delete <strong>${esc(rule.name)}</strong>? The board keeps running it until the rules are sent again. If the rule is active then, the board ends it first and does its end action.</p>`, 'Delete', true))) return;
  await save((c) => { roomOf(c, room).rules = roomOf(c, room).rules.filter((r) => r.id !== id); });
}
const toggleRule = (room, id) => save((c) => { const r = roomOf(c, room).rules.find((x) => x.id === id); if (r) r.enabled = !r.enabled; });

/* ---------- talking to a board with the approval password ---------- */

const keyId = (password) => fwHmacSha256(password, 'sensorfw-key-id').slice(0, 8);
// The approval password, checked against what the board says about its own
async function password(room) {
  const info = live[room] && live[room].info;
  if (!info) throw new Error('The board does not answer.');
  if (!info.key) throw new Error('This board has no approval password yet: update it once from the PC.');
  if (pass && keyId(pass) === info.key) return pass;
  const r = await openDialog({ title: 'Approval password',
    html: `<p>A board takes rules only with the approval password: the one the firmware is approved with in the Firmware Store. It stays in this page until you close it and is stored nowhere.</p>
      <label>Approval password<input name="password" type="password" autocomplete="off"></label>`,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Continue', value: 'ok', primary: true }],
    check: (v, f) => (keyId(f.password) === info.key ? '' : `This is not the approval password of ${room}.`) });
  if (!r) return null;
  pass = r.fields.password;
  return pass;
}
const signKey = (password) => fwHmacSha256(password, 'sensorfw-rules-mac');
const cryptKey = (password) => unhex(fwHmacSha256(password, 'sensorfw-rules-enc').slice(0, 32));

async function send(room) {
  const addr = addrOf(room);
  try { rulesText(room, 0); } catch (e) { await tell('These rules cannot be sent', `<p>${esc(e.message)}</p>`); return; }
  let secret;
  try { secret = await password(room); } catch (e) { note(e.message, true); return; }
  if (!secret) return;
  working = true;
  busy(`Sending the rules to ${room}`);
  try {
    const before = await ask(addr, '/rules');
    if (!before.j || !before.j.ok) throw new Error('the board did not tell its rules');
    const serial = Math.max(now(), (before.j.serial || 0) + 1), text = rulesText(room, serial);
    const nonce = crypto.getRandomValues(new Uint8Array(16));
    const body = hex(nonce) + hex(slAesCtr(cryptKey(secret), nonce, utf8(text)));
    const sig = fwHmacSha256(signKey(secret), `rules\n${room}\n${serial}\n${body}`);
    const a = await ask(addr, `/rules?serial=${serial}&sig=${sig}`, { method: 'POST', body, ms: 25000 });
    if (!a.j || !a.j.ok) throw new Error((a.j && a.j.error) || `the board answered ${a.status}`);
    await change((c) => { roomOf(c, room).sent = { serial, digest: digestOf(room), at: now(), by: USER }; });
    const count = a.j.rules;
    note(!count ? `${room} has no rules any more.` : (cfg.rooms[room] || {}).paused ? `${room} is paused: it checks its rules, but switches nothing.`
      : `${room} now runs ${count} rule${count === 1 ? '' : 's'}. It checks them every 30 seconds.`);
    await new Promise((done) => setTimeout(done, 1500));          // the board checks new rules at once
    await poll(room);
    await keepLog();
  } catch (e) {
    note(`The rules were not sent to ${room}: ${e.message}.`, true);
  } finally {
    working = false;
    busy('');
    render();
  }
}
async function pause(room) {
  await save((c) => { const r = roomOf(c, room); r.paused = !r.paused; });
  await send(room);
}
// The devices of a rule by name, and what each part of it does, in words
const deviceNames = (rule) => parts(rule).map((p) => (deviceBy(p.device) || { name: 'the device' }).name).join(' and ');
function partSays(rule) {
  const acts = parts(rule).map((p) => ({ p, d: deviceBy(p.device) })), one = acts.length === 1;
  const say = (key) => acts.filter((a) => a.p[key]).map((a) => (one ? '' : `${a.d ? a.d.name : 'device'} `) + actionText(a.p[key], a.d)).join(', ');
  return { then: say('then'), after: say('after') };
}

// Holds a rule's devices as its start or its end says for a while, or ends such a hold
async function holdRule(room, id) {
  const rule = cfg.rooms[room].rules.find((r) => r.id === id);
  if (!rule) return;
  const board = live[room] && live[room].rules, onBoard = board && board.rules.find((x) => x.id === id), says = partSays(rule);
  if (stepOf(room).state !== 'ok' || !onBoard) { await tell('Send the rules first', `<p>The board holds a rule as it has it. Press <strong>Send to board</strong> first, then try again.</p>`); return; }
  if (!(board.format >= 2)) { await tell('Newer firmware needed', `<p>Holding a rule by hand needs firmware v1.6.0 or newer on the board of ${esc(room)}. It runs ${esc(live[room].info.version)}.</p>`); return; }
  if (!rule.enabled) { await tell('Switched off', '<p>A rule that is switched off switches nothing. Switch it on and send the rules first.</p>'); return; }
  const opt = (value, label, chosen) => `<option value="${esc(value)}"${value === chosen ? ' selected' : ''}>${esc(label)}</option>`;
  const choices = [['then', says.then]].concat(says.after ? [['after', says.after]] : []);
  const r = await openDialog({ title: `Hold "${rule.name}"`,
    html: `<p>${esc(deviceNames(rule))} ${parts(rule).length > 1 ? 'stay' : 'stays'} as chosen for this long, whatever the ${esc((KINDS[rule.value] || {}).label || 'value')} is. Afterwards the rule decides again and switches if it has to.</p>
      ${onBoard.hold ? `<p class="warning">Now: ${esc(holdText(rule, onBoard))}.</p>` : ''}
      ${board.paused || rule.dry ? `<p class="warning">${board.paused ? 'The rules of this sensor are paused' : 'This rule is a dry run'}: the board only writes into the log what it would switch.</p>` : ''}
      <div class="pairs">
        <label>Hold it<select name="part">${choices.map(([v, label]) => opt(v, label, 'then')).join('')}</select></label>
        <label>for<select name="minutes">${HOLD_MINUTES.map((m) => opt(String(m), span(m * 60), '60')).join('')}</select></label>
      </div>
      <p class="hint">A hold is kept in the board's memory: if the board restarts, the hold is gone and the devices stay as they are until the rule next starts or ends.</p>`,
    buttons: [{ label: 'Cancel', value: null }].concat(onBoard.hold ? [{ label: 'End the hold now', value: 'none' }] : [], [{ label: 'Hold', value: 'hold', primary: true }]) });
  if (!r) return;
  const part = r.value === 'none' ? 'none' : r.fields.part, mins = r.value === 'none' ? 0 : +r.fields.minutes;
  let secret;
  try { secret = await password(room); } catch (e) { note(e.message, true); return; }
  if (!secret) return;
  working = true;
  busy(`Telling ${room}`);
  try {
    const serial = now(), sig = fwHmacSha256(signKey(secret), `hold\n${room}\n${serial}\n${id}\n${part}\n${mins}`);
    const a = await ask(addrOf(room), `/rules/hold?rule=${encodeURIComponent(id)}&part=${part}&minutes=${mins}&serial=${serial}&sig=${sig}`, { method: 'POST', body: '', ms: 15000 });
    if (!a.j || !a.j.ok) throw new Error((a.j && a.j.error) || `the board answered ${a.status}`);
    note(part === 'none' ? `The hold of "${rule.name}" is over: the rule decides again.` : `"${rule.name}" is held (${says[part]}) for ${span(mins * 60)}.`);
    await new Promise((done) => setTimeout(done, 2500));          // the board talks to the devices at its next turn
    await poll(room);
    await keepLog();
  } catch (e) {
    note(`The hold did not work: ${e.message}.`, true);
  } finally {
    working = false;
    busy('');
    render();
  }
}

async function tryRule(room, id) {
  const rule = cfg.rooms[room].rules.find((r) => r.id === id);
  if (!rule) return;
  const d = { name: deviceNames(rule) }, says = partSays(rule);
  if (stepOf(room).state !== 'ok') { await tell('Send the rules first', `<p>The board tries a rule as it has it. Press <strong>Send to board</strong> first, then try again.</p>`); return; }
  const r = await openDialog({ title: `Try "${rule.name}"`,
    html: `<p>The board of ${esc(room)} does one part of the rule now, whatever the ${esc((KINDS[rule.value] || {}).label || 'value')} is. That shows whether the board reaches ${esc(d.name)}.</p>`,
    buttons: [{ label: 'Cancel', value: null }].concat(says.after ? [{ label: `The end: ${says.after}`, value: 'after' }] : [], [{ label: `The start: ${says.then}`, value: 'then', primary: true }]) });
  if (!r) return;
  let secret;
  try { secret = await password(room); } catch (e) { note(e.message, true); return; }
  if (!secret) return;
  working = true;
  busy(`${room} is talking to ${d.name}`);
  try {
    const serial = now(), sig = fwHmacSha256(signKey(secret), `test\n${room}\n${serial}\n${id}\n${r.value}`);
    const a = await ask(addrOf(room), `/rules/test?rule=${encodeURIComponent(id)}&part=${r.value}&serial=${serial}&sig=${sig}`, { method: 'POST', body: '', ms: 20000 });
    if (!a.j || !a.j.ok) throw new Error((a.j && a.j.error) || `the board answered ${a.status}`);
    const results = a.j.results || [], bad = results.filter((x) => !x.ok);
    note(results.map((x) => x.note).join('; ') || 'Nothing to do.', bad.length > 0);
    await poll(room);
    await keepLog();
  } catch (e) {
    note(`The try did not work: ${e.message}.`, true);
  } finally {
    working = false;
    busy('');
    render();
  }
}

/* ---------- devices added by hand ---------- */

async function editDevice(id) {
  const old = id ? cfg.devices.find((d) => d.devId === id) : null, d = old || { name: '', devId: '', ip: '', key: '', proto: '3.3', dp: 1 };
  let made = null;
  const answer = await openDialog({ title: old ? 'Device' : 'Add a device by hand',
    html: `<p>Devices of the TuyaPulse app are listed by themselves. Add one here only when it is not in TuyaPulse.</p>
      <label>Name<input name="name" maxlength="40" value="${esc(d.name)}"></label>
      <div class="pairs"><label>Address<input name="ip" value="${esc(d.ip)}" placeholder="192.168.1.50" inputmode="decimal"></label>
      <label>Protocol<select name="proto"><option${d.proto === '3.3' ? ' selected' : ''}>3.3</option><option${d.proto === '3.4' ? ' selected' : ''}>3.4</option></select></label>
      <label>Switch data point<input name="dp" type="number" min="1" max="255" value="${esc(d.dp || 1)}"></label></div>
      <label>Device id<input name="devId" class="mono" value="${esc(d.devId)}" autocomplete="off"></label>
      <label>Local key (16 characters)<input name="key" class="mono" value="${esc(d.key)}" autocomplete="off"></label>`,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Save', value: 'ok', primary: true }],
    check: (v, f) => {
      const devId = f.devId.trim();
      if (!f.name.trim()) return 'Give the device a name.';
      if (!/^\d{1,3}(\.\d{1,3}){3}$/.test(f.ip.trim())) return 'The address is four numbers with dots.';
      if (!/^[A-Za-z0-9]{6,32}$/.test(devId)) return 'The device id is 6 to 32 letters and digits.';
      if (utf8(f.key).length !== 16) return 'The local key has 16 characters.';
      if ((!old || old.devId !== devId) && devices().some((x) => x.id === devId)) return 'A device with this id is in the list already.';
      made = { name: f.name.trim(), ip: f.ip.trim(), proto: f.proto, dp: Math.min(255, Math.max(1, parseInt(f.dp, 10) || 1)), devId, key: f.key };
      return '';
    } });
  if (!answer || !made) return;
  await save((c) => {
    const i = old ? c.devices.findIndex((x) => x.devId === old.devId) : -1;
    if (i >= 0) c.devices[i] = made; else c.devices.push(made);
    if (old && old.devId !== made.devId) Object.values(c.rooms).forEach((r) => r.rules.forEach((x) => { if (x.device === old.devId) x.device = made.devId; (Array.isArray(x.more) ? x.more : []).forEach((p) => { if (p.device === old.devId) p.device = made.devId; }); }));
  });
}
async function deleteDevice(id) {
  const d = cfg.devices.find((x) => x.devId === id), used = rulesUsing(id);
  if (!d) return;
  if (used.length) { await tell('Still in use', `<p><strong>${esc(d.name)}</strong> is used by: ${esc(used.join(', '))}. Change or delete those rules first.</p>`); return; }
  if (!(await confirmDialog('Delete the device', `<p>Delete <strong>${esc(d.name)}</strong> from this list?</p>`, 'Delete', true))) return;
  await save((c) => { c.devices = c.devices.filter((x) => x.devId !== id); });
}
async function readDevice(id) {
  const d = deviceBy(id);
  if (!d || !TUYA) return;
  deviceState[id] = { error: 'asking…' };
  showDevices();
  try { deviceState[id] = { dps: await TUYA.status({ ip: d.ip, id: d.id, key: d.key, version: d.proto }) }; } catch (e) { deviceState[id] = { error: e.message }; }
  showDevices();
}

/* ---------- settings ---------- */

async function settings() {
  const z = zone(), auto = (() => { const old = cfg.tz; cfg.tz = ''; const a = zone(); cfg.tz = old; return a; })();
  const boards = roomNames().map((r) => `<tr><td>${esc(r)}</td><td class="mono">${esc(addrOf(r) || '–')}</td><td>${live[r] && live[r].info ? esc(live[r].info.version) : ''}</td></tr>`).join('');
  let found = null, place = cfg.place;
  const r = await openDialog({ title: 'Settings', wide: true,
    html: `<h3>Time zone of the rules with hours</h3>
      <p>The boards get the time from the internet and work out the local time themselves. In use: <span class="mono">${esc(z.tz)}</span> (${esc(z.from || 'from the clock of this browser')}).
      ${auto.fixed ? 'This time zone is not in the app\'s list, so it is sent without daylight saving: set it by hand below if your clocks change.' : ''}</p>
      <label>Time zone by hand, in POSIX form (empty: from this browser)<input name="tz" class="mono" maxlength="47" value="${esc(cfg.tz)}" placeholder="${esc(auto.tz)}"></label>
      <h3>Place of the house, for rules with sunrise or sunset</h3>
      <p>The boards work out sunrise and sunset themselves from these two numbers (a map shows them for any place; two decimals are enough). South and west are negative.</p>
      <div class="pairs"><label>Latitude (-90 to 90)<input name="lat" inputmode="decimal" value="${esc(cfg.place ? cfg.place.lat : '')}" placeholder="-36.85"></label>
      <label>Longitude (-180 to 180)<input name="lon" inputmode="decimal" value="${esc(cfg.place ? cfg.place.lon : '')}" placeholder="174.76"></label></div>
      <h3>Boards</h3>
      <div class="scroll"><table><thead><tr><th>Sensor</th><th>Address</th><th>Firmware</th></tr></thead><tbody>${boards || '<tr class="empty"><td colspan="3">None yet.</td></tr>'}</tbody></table></div>
      <div class="pairs"><label>Network of the boards (first three numbers)<input name="net" value="${esc(network())}" placeholder="192.168.1" inputmode="decimal"></label>
      <label>Add a board by its address<input name="addr" placeholder="192.168.1.95"></label></div>`,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Save', value: 'ok', primary: true }],
    check: async (v, f) => {
      if (f.tz.trim() && !/^[A-Za-z0-9<>+\-:,./]{3,47}$/.test(f.tz.trim())) return 'A POSIX time zone looks like NZST-12NZDT,M9.5.0,M4.1.0/3 (no spaces).';
      if (f.net.trim() && !NET_RE.test(f.net.trim())) return 'The network is three numbers with dots, like 192.168.1.';
      if (f.lat.trim() || f.lon.trim()) {
        const lat = Number(f.lat.trim().replace(',', '.')), lon = Number(f.lon.trim().replace(',', '.'));
        if (!f.lat.trim() || !f.lon.trim() || !Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180) return 'The place is two numbers: latitude from -90 to 90 and longitude from -180 to 180.';
        place = { lat: Math.round(lat * 10000) / 10000, lon: Math.round(lon * 10000) / 10000 };
      } else {
        place = null;
      }
      if (f.addr.trim()) {
        if (!ADDR_RE.test(f.addr.trim())) return 'That is not an address.';
        try { found = { addr: f.addr.trim(), info: await fetchInfo(f.addr.trim(), 4000) }; } catch (e) { return `No sensor board answered at ${f.addr.trim()} (${e.message}).`; }
      }
      return '';
    } });
  if (!r) return;
  keep.set('net', r.fields.net.trim());
  await save((c) => { c.tz = r.fields.tz.trim(); c.place = place; if (found) c.boards[found.info.room] = { addr: found.addr }; });
  if (found) note(`${found.info.room} answers at ${found.addr}.`);
  await pollAll();
}

/* ---------- start ---------- */

$('tabs').addEventListener('click', (e) => { const t = e.target.dataset.tab; if (t) { tab = t; keep.set('tab', t); render(); if (t === 'timeline') loadTimeline(); } });
$('tl-room').addEventListener('change', () => { tl.room = $('tl-room').value; loadTimeline(); });
$('tl-range').addEventListener('click', (e) => { const r = e.target.dataset.range; if (r && r !== tl.range) { tl.range = r; loadTimeline(); } });
let tlResize = 0;
addEventListener('resize', () => { clearTimeout(tlResize); tlResize = setTimeout(() => { if (tab === 'timeline') showTimeline(); }, 150); });
$('find').addEventListener('click', findBoards);
$('settings').addEventListener('click', settings);
$('log-filter').addEventListener('change', showLog);
$('device-add').addEventListener('click', () => editDevice(''));
$('rooms').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-act]');
  if (!b || working) return;
  const { act, room, id } = b.dataset;
  if (act === 'add') editRule(room, '');
  else if (act === 'edit') editRule(room, id);
  else if (act === 'delete') deleteRule(room, id);
  else if (act === 'toggle') toggleRule(room, id);
  else if (act === 'try') tryRule(room, id);
  else if (act === 'hold') holdRule(room, id);
  else if (act === 'send') send(room);
  else if (act === 'pause') pause(room);
});
$('device-rows').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-act]');
  if (!b) return;
  if (b.dataset.act === 'read') readDevice(b.dataset.id);
  else if (b.dataset.act === 'edit') editDevice(b.dataset.id);
  else if (b.dataset.act === 'delete') deleteDevice(b.dataset.id);
});

// One look round: the rooms the box knows, what their boards answer, and a
// search for the boards that did not
let ticking = false;
async function tick(now_) {
  if (ticking || (now_ !== true && (document.hidden || working || dlg.open))) return;
  ticking = true;
  try {
    await readNas();
    if (tab === 'devices') await loadTuya();
    await pollAll();
    if (tab === 'timeline') await loadTimeline();
    await autoFind();
  } finally { ticking = false; }
}

(async () => {
  if (!FS) {
    ['find', 'settings', 'device-add'].forEach((id) => { $(id).disabled = true; });
    note(NO_ACCESS, true);
    render();
    return;
  }
  if (TABS.includes(keep.get('tab'))) tab = keep.get('tab');
  try {
    const roots = await FS.roots();
    root = (roots.find((r) => r.home) || roots[0] || {}).name || null;
    if (!root) throw new Error('this account has no folder on the box');
    await loadAll();
  } catch (e) {
    ['find', 'device-add'].forEach((id) => { $(id).disabled = true; });
    note('The rules on the box could not be read: ' + e.message, true);
    render();
    return;
  }
  if (location.protocol === 'https:') note('ShareOS is open over HTTPS. A browser then does not let this page talk to the sensor boards, which only speak HTTP: open ShareOS with http:// in the home network to send rules.', true);
  render();
  await tick(true);
  setInterval(tick, POLL_MS);
  document.addEventListener('visibilitychange', tick);
})();
