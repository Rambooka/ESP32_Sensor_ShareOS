'use strict';

/**
 * SensorBoard Firmware Store – firmware for the ESP32/ESP8266 room sensors
 * whose values SensorBoard shows (https://github.com/Rambooka/ESP32_Sensor_ShareOS).
 *
 * The store is a folder on the box (ShareOS.fs, permission "files"):
 *   firmwarestore/store.json      the firmware files, their approval, the sensors seen
 *   firmwarestore/history.json    every step, newest last
 *   firmwarestore/firmware/*.bin  the firmware files
 *
 * A web app has no program of its own on the box, so the browser does the
 * work: it reads a firmware from the box and sends it to the sensor over the
 * home network (http://<sensor>/update). That is why updating needs a browser
 * at home and ShareOS opened with http://.
 *
 * A sensor takes a firmware only with a signature made with the approval
 * password (HMAC-SHA256 of "type\nversion\nsha256"). Approving here makes that
 * signature; the password itself is never stored. So an approved file can be
 * sent by anyone who can open the store, and no other file can be sent at all.
 */

const SOS = window.ShareOS || null;
const FS = (SOS && SOS.fs) || null;
// A window gets its access to the folders of the box from ShareOS when it is
// opened there, for 8 hours. ShareOS opens it without that access when its
// own sign-in has run out. Say what helps in each case.
const NO_ACCESS = new URLSearchParams(location.search).has('origin')
  ? 'ShareOS opened this window without access to the folders of the box. That happens when the sign-in to ShareOS has run out: sign in to ShareOS again, then open the Firmware Store from there. Reloading this window does not help.'
  : 'The Firmware Store has to be opened from ShareOS, which gives it access to the folder of the box where it keeps its files. Open it from the apps of the box.';
const RAN_OUT = 'the access of this window to the box has run out (it lasts 8 hours). Close this window, sign in to ShareOS if it asks, and open the Firmware Store from there again.';
const NAS = (SOS && SOS.sensors) || null;
const USER = (SOS && SOS.user) || 'guest';
const LOCALE = !SOS || !SOS.lang || SOS.lang === 'en' ? 'en-GB' : SOS.lang;
const $ = (id) => document.getElementById(id);
const esc = (s) => String(s == null ? '' : s).replace(/[&<>'"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', "'": '&#39;', '"': '&quot;' }[c]));

const DIR = 'firmwarestore', FW_DIR = DIR + '/firmware';
const MAX_HISTORY = 3000;      // entries kept
const SHOWN_HISTORY = 300;     // entries listed
const POLL_MS = 20000;         // how often the sensors are asked while the app is open
const FRESH = 600;             // a room with a value on the box in the last 10 minutes has its board switched on
const RESCAN_MS = 600000;      // the network is searched again at the earliest after this, for the same rooms
const NET_RE = /^\d{1,3}\.\d{1,3}\.\d{1,3}$/;
const KEY_ID_TEXT = 'sensorfw-key-id';
const STATES = { pending: ['warn', 'waiting for approval'], approved: ['ok', 'approved'], rejected: ['err', 'rejected'], revoked: ['', 'approval withdrawn'] };
const EVENTS = { upload: 'uploaded', approve: 'approved', reject: 'rejected', revoke: 'approval withdrawn', delete: 'deleted', notes: 'release notes changed',
  update_ok: 'sensor updated', update_failed: 'update failed', key_reset: 'approval password reset', forget: 'sensor removed from the list' };

let root = null;                                              // the folder root of the box the store is in
let roots = [];
let store = { format: 1, key_id: '', firmware: [], sensors: {}, hidden: [] };
let history = [];
let live = {};                                                // room -> { info, at } or { failed, error }: what the boards answered
let nas = {};                                                 // room -> { time, temperature, humidity }: what the box has of them
let nasOrder = [];
let nasNow = 0;                                               // the clock of the box at that moment
let scanning = false, scanned = 0, scannedFor = '';           // the search for boards in the network
let findProblem = '';                                         // why that search cannot run
let tab = 'sensors';
let working = false;                                          // an update is running: no polling meanwhile

const keep = {
  get(k) { try { return localStorage.getItem('fwstore_' + k); } catch (_) { return null; } },
  set(k, v) { try { localStorage.setItem('fwstore_' + k, v); } catch (_) { /* not kept */ } }
};

/* ---------- small things ---------- */

const now = () => Math.floor(Date.now() / 1000);
const when = (t) => (t ? new Date(t * 1000).toLocaleString(LOCALE, { dateStyle: 'medium', timeStyle: 'short' }) : '');
const size = (b) => (b >= 1048576 ? (b / 1048576).toFixed(2) + ' MB' : Math.round(b / 1024) + ' KB');
function span(sec) {
  if (sec < 90) return `${Math.round(sec)} s`;
  if (sec < 5400) return `${Math.round(sec / 60)} min`;
  if (sec < 2 * 86400) return `${Math.round(sec / 3600)} h`;
  return `${Math.round(sec / 86400)} days`;
}
const ago = (t) => (now() - t < 90 ? 'just now' : span(now() - t) + ' ago');
const badge = (cls, text, title) => `<span class="badge ${cls}"${title ? ` title="${esc(title)}"` : ''}>${esc(text)}</span>`;

// "esp32s3-dht11" -> "ESP32-S3 · DHT11": from a firmware or a sensor that names both, else from the type itself
const CHIPS = { esp32s3: 'ESP32-S3', esp32c3: 'ESP32-C3', esp32: 'ESP32', esp8266: 'ESP8266' };
const PARTS = { 'am2302': 'AM2302/DHT22', 'dht11': 'DHT11', 'aht20-bmp280': 'AHT20+BMP280' };
const chipOf = (type) => String(type || '').split('-')[0];
function typeLabel(type) {
  const c = chipOf(type), p = String(type).slice(c.length + 1);
  return (CHIPS[c] || c.toUpperCase()) + ' · ' + (PARTS[p] || p.toUpperCase());
}

// v1.4.0 < v1.4.0-2-g1a2b3c4 (two commits later) < v1.4.1; a "+" (uncommitted) comes after its version.
// null when the two cannot be put in order.
function versionParts(v) {
  const m = /^v?(\d+)\.(\d+)(?:\.(\d+))?(?:-(\d+)-g[0-9a-f]+)?(\+)?$/.exec(v || '');
  return m ? [+m[1], +m[2], +(m[3] || 0), +(m[4] || 0), m[5] ? 1 : 0] : null;
}
function cmpVersion(a, b) {
  if (a === b) return 0;
  const x = versionParts(a), y = versionParts(b);
  if (!x || !y) return null;
  for (let i = 0; i < 5; i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1;
  return 0;
}
const byVersionDown = (a, b) => { const c = cmpVersion(a.version, b.version); return c == null ? (a.uploaded_at < b.uploaded_at ? 1 : -1) : -c; };

const ofType = (type) => store.firmware.filter((f) => f.type === type).sort(byVersionDown);
const latestApproved = (type) => ofType(type).find((f) => f.state === 'approved') || null;
const firmwareById = (id) => store.firmware.find((f) => f.id === id) || null;

/* ---------- messages ---------- */

// A line under the header. Good news goes away by itself, a problem stays until the next message.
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
// A button inside the body with data-act answers { value: 'act', act, id }.
function openDialog({ title, html, buttons, wide, check, locked }) {
  return new Promise((resolve) => {
    $('dlg-title').textContent = title;
    $('dlg-body').innerHTML = html;
    $('dlg-error').hidden = true;
    dlg.classList.toggle('wide', !!wide);
    dlg.classList.toggle('full', wide === 'full');
    $('dlg-actions').innerHTML = (buttons || []).map((b, i) => `<button type="button" data-i="${i}" class="${b.primary ? 'primary' : ''}${b.danger ? ' danger' : ''}">${esc(b.label)}</button>`).join('');
    dlgState = { buttons: buttons || [], resolve, check, locked: !!locked };
    if (!dlg.open) dlg.showModal();
    const first = $('dlg-body').querySelector('input:not([type=hidden]), textarea, select') || $('dlg-actions').querySelector('.primary') || $('dlg-actions').querySelector('button');
    if (first) first.focus({ preventScroll: true });
    dlg.scrollTop = 0;
  });
}
function dialogFields() {
  const f = {};
  $('dlg-body').querySelectorAll('[name]').forEach((el) => { f[el.name] = el.type === 'checkbox' ? el.checked : el.value; });
  return f;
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
  if (value == null) { if (!s.locked) endDialog(null); return; }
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
$('dlg-body').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-act]');
  if (b && dlgState && !dlgState.locked) endDialog({ value: 'act', act: b.dataset.act, id: b.dataset.id, fields: dialogFields() });
});
$('dlg-form').addEventListener('submit', (e) => {       // Enter in a field: the main button
  e.preventDefault();
  const main = dlgState && (dlgState.buttons.find((b) => b.primary) || dlgState.buttons.find((b) => b.value != null));
  if (main) dialogAnswer(main.value);
});
dlg.addEventListener('cancel', (e) => { e.preventDefault(); dialogAnswer(null); });   // Esc

const confirmDialog = (title, html, label, danger) => openDialog({ title, html, buttons: [{ label: 'Cancel', value: null }, { label, value: 'ok', primary: !danger, danger }] }).then((r) => !!r);
const tell = (title, html, wide) => openDialog({ title, html, wide, buttons: [{ label: 'Close', value: null, primary: true }] });

// A dialog that shows work going on. Returns { step, progress, finish }.
function openProgress(title) {
  openDialog({ title, html: '<ul class="steps" id="steps"></ul><progress id="bar" value="0" max="1" hidden></progress>', buttons: [], locked: true });
  let current = null;
  const settle = (cls) => { if (current) current.className = cls; current = null; };
  return {
    step(text) { settle('done'); current = document.createElement('li'); current.textContent = text; $('steps').append(current); $('bar').hidden = true; },
    progress(f) { $('bar').hidden = false; $('bar').value = f; },
    // the last line, then a Close button; resolves when the dialog is closed
    finish(ok, text) {
      settle(ok ? 'done' : 'failed');
      $('bar').hidden = true;
      const li = document.createElement('li');
      li.className = ok ? 'done' : 'failed';
      li.textContent = text;
      $('steps').append(li);
      return new Promise((resolve) => {
        $('dlg-actions').innerHTML = '<button type="button" data-i="0" class="primary">Close</button>';
        dlgState = { buttons: [{ value: null }], resolve, locked: false };
        $('dlg-actions').querySelector('button').focus();
      });
    }
  };
}

/* ---------- the store folder on the box ---------- */

const missing = (e) => /^not found/.test(e.message);
async function readJson(name) {
  try { return JSON.parse(await (await FS.open(root, DIR, name)).text()); } catch (e) { if (missing(e)) return null; throw e; }
}
async function writeJson(name, value) {
  await FS.mkdir(root, '', DIR).catch(() => {});                 // there already: fine
  const f = await FS.open(root, DIR, name, { write: true, create: true });
  await f.save(new Blob([JSON.stringify(value, null, 1)], { type: 'application/json' }));
}
function normal(j) {
  j = j && typeof j === 'object' ? j : {};
  return { format: 1, key_id: typeof j.key_id === 'string' ? j.key_id : '', firmware: Array.isArray(j.firmware) ? j.firmware : [],
    sensors: j.sensors && typeof j.sensors === 'object' ? j.sensors : {}, hidden: Array.isArray(j.hidden) ? j.hidden : [] };
}
// Every change reads the file again first: another account may have changed it meanwhile.
async function change(fn) {
  const fresh = normal(await readJson('store.json'));
  const result = fn(fresh);
  await writeJson('store.json', fresh);
  store = fresh;
  return result;
}
async function record(event, fields) {
  const list = (await readJson('history.json')) || [];
  list.push({ t: now(), by: USER, event, ...fields });
  await writeJson('history.json', list.slice(-MAX_HISTORY));
  history = list.slice(-MAX_HISTORY);
}
async function loadStore() {
  store = normal(await readJson('store.json'));
  history = (await readJson('history.json')) || [];
  if (!Array.isArray(history)) history = [];
}

/* ---------- the sensors: what the box has, what the boards answer ---------- */

async function readNas() {
  if (!NAS) return;
  try {
    const box = await NAS.list(), by = {}, order = [];
    box.series.slice().sort((a, b) => a.id - b.id).forEach((s) => {
      if (!by[s.device]) { by[s.device] = { time: 0 }; order.push(s.device); }
      by[s.device].time = Math.max(by[s.device].time, s.time || 0);
      if (/temp(erature)?$/i.test(s.name)) by[s.device].temperature = s.value;
      if (/hum(idity)?$/i.test(s.name)) by[s.device].humidity = s.value;
    });
    nas = by; nasOrder = order; nasNow = box.now || now();
  } catch (_) { /* then the list stays as it was: the boards known so far still answer for themselves */ }
}
// how long ago the box had the last value of a room; Infinity when it has none
const nasAge = (room) => (nas[room] && nas[room].time ? Math.max(0, (nasNow || now()) - nas[room].time) : Infinity);

const urlOf = (addr, path) => `http://${addr}${path}`;
// The address of a board as a link to the board's own page (values, rules, state), in a new tab
const boardLink = (addr) => `<a href="${esc(urlOf(addr, '/'))}" target="_blank" rel="noopener" title="Open the page of this board: its values and state right now">${esc(addr)}</a>`;
async function fetchInfo(addr, ms) {
  const stop = new AbortController(), timer = setTimeout(() => stop.abort(), ms);
  try {
    const j = await (await fetch(urlOf(addr, '/info'), { signal: stop.signal, cache: 'no-store' })).json();
    // anything in the network can answer: take only what has the shape of a sensor's answer
    if (!j || j.app !== 'sensorfw' || typeof j.room !== 'string' || !/^[a-z][a-z0-9_-]{0,31}$/.test(j.room)) throw new Error('not a sensor');
    if (typeof j.type !== 'string' || !/^[a-z0-9-]{3,40}$/.test(j.type) || typeof j.version !== 'string' || j.version.length > 40) throw new Error('not a sensor');
    return { ...j, key: typeof j.key === 'string' ? j.key : '', rssi: +j.rssi || 0, uptime: +j.uptime || 0, heap: +j.heap || 0, mac: String(j.mac || '').slice(0, 20), build: j.build === 'room' ? 'room' : 'type' };
  } finally { clearTimeout(timer); }
}
async function poll(room) {
  const known = store.sensors[room];
  if (!known || !known.addr) return;
  try {
    const info = await fetchInfo(known.addr, 4000);
    if (info.room !== room) throw new Error(`this address now answers as ${info.room}`);
    live[room] = { info, at: now() };
  } catch (e) {
    live[room] = { info: null, failed: now(), error: e.name === 'AbortError' ? 'no answer' : e.message };
  }
}
// What a board said about itself is kept in the store, so the list is there
// before the boards have answered. Written only when something changed: the
// drive of the box may be asleep.
async function remember() {
  const news = {};
  for (const [room, l] of Object.entries(live)) {
    const i = l.info, k = store.sensors[room];
    if (i && k && (k.type !== i.type || k.version !== i.version || k.chip !== i.chip || k.sensor !== i.sensor))
      news[room] = { ...k, type: i.type, version: i.version, chip: i.chip, sensor: i.sensor, seen: now() };
  }
  if (Object.keys(news).length) await change((s) => { Object.assign(s.sensors, news); });
}
async function pollAll() {
  await Promise.all(Object.keys(store.sensors).map(poll));
  try { await remember(); } catch (e) { note('The store on the box could not be written: ' + e.message, true); }
  render();
}

function network() {
  const ip4 = /^(\d{1,3}\.\d{1,3}\.\d{1,3})\.\d{1,3}$/;
  const fromSensor = Object.values(store.sensors).map((s) => ip4.exec(s.addr || '')).find(Boolean);
  const fromBox = /^127\./.test(location.hostname) ? null : ip4.exec(location.hostname);
  return keep.get('net') || (fromSensor && fromSensor[1]) || (fromBox && fromBox[1]) || '';
}
// The list of sensors is the list of rooms that send values to the MQTT broker
// of the box. The box hands an app the numbers only, not the address a board
// reports, so the app asks every address of the home network for /info once and
// keeps the answers in the store.
async function scan(net) {
  const todo = Array.from({ length: 254 }, (_, i) => `${net}.${i + 1}`), found = [];
  let done = 0;
  scanning = true;
  $('find').disabled = true;
  render();
  const worker = async () => {
    while (todo.length) {
      const addr = todo.shift();
      try { found.push({ addr, info: await fetchInfo(addr, 1800) }); } catch (_) { /* nobody there, or not a sensor */ }
      busy(`Looking for the sensor boards in ${net}.x`, ++done / 254);
    }
  };
  try {
    await Promise.all(Array.from({ length: 48 }, worker));
    if (found.length) {
      await change((s) => found.forEach(({ addr, info }) => { s.sensors[info.room] = { addr, type: info.type, version: info.version, chip: info.chip, sensor: info.sensor, seen: now() }; }));
      found.forEach(({ info }) => { live[info.room] = { info, at: now() }; });
    }
  } finally {
    scanning = false;
    scanned = Date.now();
    $('find').disabled = false;
    busy('');
  }
  return found;
}
// Rooms the box hears from right now whose board the app cannot reach: new
// ones, and ones whose address has changed
const lostRooms = () => nasOrder.filter((r) => !store.hidden.includes(r) && nasAge(r) < FRESH && !(live[r] && live[r].info));
// Runs by itself after every look at the box
async function autoFind() {
  if (scanning || working) return;
  const lost = lostRooms(), key = lost.join(',');
  findProblem = '';
  if (!lost.length) return;
  if (location.protocol === 'https:') { findProblem = 'Over HTTPS the browser does not let this page reach the boards.'; render(); return; }
  const net = network();
  if (!NET_RE.test(net)) { findProblem = 'The network of the sensors is not known: enter its first three numbers under Settings.'; note(findProblem, true); render(); return; }
  if (key === scannedFor && Date.now() - scanned < RESCAN_MS) return;
  scannedFor = key;
  try { await scan(net); } catch (e) { note('The store on the box could not be written: ' + e.message, true); }
  render();
}
// The button: the same search, asked for
async function findSensors() {
  let net = network();
  if (!NET_RE.test(net)) {
    const r = await openDialog({ title: 'Find sensors', html: '<p>Which network are the sensors in? Give the first three numbers of their addresses.</p><label>Network<input name="net" placeholder="192.168.1" inputmode="decimal"></label>',
      buttons: [{ label: 'Cancel', value: null }, { label: 'Search', value: 'ok', primary: true }],
      check: (v, f) => (NET_RE.test(f.net.trim()) ? '' : 'Three numbers with dots, like 192.168.1') });
    if (!r) return;
    net = r.fields.net.trim();
    keep.set('net', net);
  }
  if (scanning) return;
  let found;
  try { found = await scan(net); } catch (e) { note('The store on the box could not be written: ' + e.message, true); return; }
  note(found.length ? `${found.length} sensor board${found.length === 1 ? '' : 's'} answered: ${found.map((f) => f.info.room).sort().join(', ')}.`
    : `No sensor board answered in ${net}.x. Boards need firmware v1.4.0 or newer, and this browser must be in the same network.`);
  render();
}

// What the row of a sensor says: its badges and whether it can be updated
function sensorView(room) {
  const known = store.sensors[room] || null, l = live[room] || {}, info = l.info || null;
  const type = info ? info.type : known && known.type, version = info ? info.version : known && known.version;
  const target = type ? latestApproved(type) : null;
  const v = { room, known, info, type, version, target, badges: [], canUpdate: false, behind: false, blocked: false, count: '' };
  if (!known) {
    const age = nasAge(room);
    if (age >= FRESH) v.badges.push(['', 'silent', age === Infinity ? 'The box has no value from this room.' : `The box has had no value from this room for ${span(age)}: its board is off or out of reach.`]);
    else if (findProblem) v.badges.push(['', 'not looked for', findProblem]);
    else if (scanning || !scanned) v.badges.push(['', 'looking for its board…', '']);
    else v.badges.push(['warn', 'board does not answer', 'This room sends values to the box, but no board answered the store. Its firmware is older than v1.4.0: update it from the PC once (python tools/ota.py <room>). After that it shows up here by itself.']);
    v.count = 'unknown';
    return v;
  }
  if (!info) {
    v.badges.push(l.failed ? ['err', 'not reachable', `No answer from ${known.addr} (${l.error}).${known.seen ? ' Last seen ' + ago(known.seen) + '.' : ''}`] : ['', 'asking…', '']);
    v.count = l.failed ? 'unreachable' : 'unknown';
  }
  let blocked = false;
  if (info && !info.key) {
    blocked = true;
    v.badges.push(['warn', 'no approval password', 'This board holds no approval password, so it refuses every firmware from the store. Put [store] key into secrets.ini and update the board from the PC once.']);
  } else if (info && store.key_id && info.key !== store.key_id) {
    blocked = true;
    v.badges.push(['warn', 'other approval password', 'This board holds another approval password than the one this store approves with, so it refuses the store’s firmware. Update it from the PC once with the right [store] key.']);
  }
  v.blocked = blocked;
  if (!target) {
    v.badges.push(['', 'no approved firmware', 'Nothing is approved for this type yet.']);
    if (!v.count) v.count = 'unknown';
    return v;
  }
  const c = cmpVersion(version, target.version);
  if (c === 0) { v.badges.push(['ok', 'up to date', '']); if (!v.count) v.count = 'current'; } else if (c === 1) {
    v.badges.push(['info', 'ahead of the store', 'This board runs a newer firmware than the latest approved one.']);
    if (!v.count) v.count = 'current';
  } else {
    v.badges.push(['warn', c === -1 ? 'behind' : 'other version', c === -1 ? '' : 'The versions cannot be put in order.']);
    v.behind = true;
    v.canUpdate = !!info && !blocked;
    if (!v.count) v.count = 'behind';
  }
  return v;
}
function roomNames() {
  const names = [...new Set([...nasOrder, ...Object.keys(store.sensors)])].filter((r) => !store.hidden.includes(r));
  return names.sort((a, b) => { const i = nasOrder.indexOf(a), j = nasOrder.indexOf(b); return i >= 0 && j >= 0 ? i - j : i >= 0 ? -1 : j >= 0 ? 1 : a.localeCompare(b); });
}

/* ---------- view ---------- */

function render() {
  document.querySelectorAll('#tabs button').forEach((b) => b.setAttribute('aria-pressed', b.dataset.tab === tab));
  for (const t of ['sensors', 'firmware', 'history']) $('tab-' + t).hidden = t !== tab;
  const views = roomNames().map(sensorView);
  showChips(views);
  showSensors(views);
  showTypes(views);
  showHistory();
}

function showChips(views) {
  const behind = views.filter((v) => v.behind && v.known).length, waiting = store.firmware.filter((f) => f.state === 'pending').length;
  $('chips').innerHTML = (behind ? `<button class="chip warn" data-go="sensors">${behind} sensor${behind === 1 ? '' : 's'} behind</button>` : '')
    + (waiting ? `<button class="chip info" data-go="firmware">${waiting} firmware waiting for approval</button>` : '');
  if (SOS && SOS.status) {
    const call = behind ? SOS.status.set({ text: `${behind} sensor${behind === 1 ? '' : 's'} behind`, state: 'warn', ttl: 600 }) : SOS.status.clear();
    if (call && call.catch) call.catch(() => {});      // the chip in the header of ShareOS is an extra
  }
}

function showSensors(views) {
  const count = (k) => views.filter((v) => v.count === k).length;
  const totals = [['', views.length, 'sensors'], ['ok', count('current'), 'up to date'], [count('behind') ? 'warn' : '', count('behind'), 'behind'], [count('unreachable') ? 'err' : '', count('unreachable'), 'not reachable']];
  $('totals').innerHTML = totals.map(([cls, n, label]) => `<div class="total ${cls}"><b>${n}</b><span>${label}</span></div>`).join('');
  $('sensor-rows').innerHTML = views.map((v) => {
    const box = nas[v.room], i = v.info;
    const values = box && box.temperature != null ? `${box.temperature.toLocaleString(LOCALE, { maximumFractionDigits: 1 })} °C${box.humidity != null ? ' · ' + Math.round(box.humidity) + ' %' : ''}` : '';
    const acts = (v.canUpdate ? `<button class="small primary" data-act="update" data-room="${esc(v.room)}" title="Update to ${esc(v.target.version)}">Update</button>` : '')
      + (v.known ? `<button class="small" data-act="sensor" data-room="${esc(v.room)}">Details</button>`
        : `<button class="small" data-act="hide" data-room="${esc(v.room)}" title="For a device that is not one of these sensor boards">Hide</button>`);
    return `<tr><td class="nowrap"><span class="dot ${i ? 'on' : v.known && (live[v.room] || {}).failed ? 'off' : ''}"></span><strong>${esc(v.room)}</strong>${values ? `<span class="sub">${esc(values)}</span>` : ''}</td>
      <td class="nowrap">${v.type ? esc(typeLabel(v.type)) : '–'}${v.known ? `<span class="sub mono">${boardLink(v.known.addr)}${i ? ` · ${i.rssi} dBm` : ''}</span>` : ''}</td>
      <td class="nowrap">${v.version ? esc(v.version) : '–'}${i && i.build === 'room' ? '<span class="sub" title="A build made for this one room on the PC, not a file from the store">room build</span>' : ''}</td>
      <td class="nowrap">${v.target ? esc(v.target.version) : '–'}</td>
      <td>${v.badges.map((b) => badge(b[0], b[1], b[2])).join(' ')}</td>
      <td class="acts"><div>${acts}</div></td></tr>`;
  }).join('') || '<tr class="empty"><td colspan="6">No sensors yet. Every room that sends values to the MQTT broker of this box shows up here by itself.</td></tr>';
  // what the states mean, once each
  const hints = new Map();
  views.forEach((v) => v.badges.forEach((b) => { if (b[2] && !hints.has(b[1])) hints.set(b[1], b[2]); }));
  $('sensor-hint').innerHTML = [...hints].map(([word, text]) => `<strong>${esc(word)}:</strong> ${esc(text)}`).join('<br>');
}

function showTypes(views) {
  const types = [...new Set([...store.firmware.map((f) => f.type), ...views.map((v) => v.type).filter(Boolean)])].sort();
  $('type-rows').innerHTML = types.map((type) => {
    const all = ofType(type), top = all.find((f) => f.state === 'approved'), waiting = all.filter((f) => f.state === 'pending');
    const mine = views.filter((v) => v.type === type && v.known), behind = mine.filter((v) => v.behind), ready = behind.filter((v) => v.canUpdate);
    const picture = window.fwWiring(type);
    const newer = top ? waiting.filter((f) => cmpVersion(f.version, top.version) !== -1) : waiting;
    return `<tr><td class="nowrap"><strong>${esc(typeLabel(type))}</strong><span class="sub mono">${esc(type)}</span></td>
      <td>${picture ? `<button class="thumb" data-act="wiring" data-type="${esc(type)}" title="How the sensor is wired" aria-label="Wiring of ${esc(typeLabel(type))}">${picture.svg}</button>` : '–'}</td>
      <td class="nowrap">${top ? `${badge('ok', top.version)}<span class="sub">${esc(when(top.decided_at))}, ${esc(top.decided_by)}</span>` : badge('', 'none approved')}</td>
      <td>${newer.map((f) => badge('warn', f.version + ' waiting')).join(' ') || '–'}</td>
      <td>${!mine.length ? '–' : !top ? `${mine.length} sensor${mine.length === 1 ? '' : 's'}<span class="sub">${esc(mine.map((v) => v.room).join(', '))}</span>`
        : `${mine.length - behind.length} of ${mine.length} up to date${behind.length ? `<span class="sub">behind: ${esc(behind.map((v) => v.room).join(', '))}</span>` : ''}`}</td>
      <td>${top && top.notes ? esc(top.notes.length > 140 ? top.notes.slice(0, 140) + '…' : top.notes) : '–'}</td>
      <td class="acts"><div>${ready.length ? `<button class="small primary" data-act="update-all" data-type="${esc(type)}">Update ${ready.length} sensor${ready.length === 1 ? '' : 's'}</button>` : ''}
        <button class="small" data-act="versions" data-type="${esc(type)}">Versions (${all.length})</button></div></td></tr>`;
  }).join('') || '<tr class="empty"><td colspan="7">No firmware yet. Build the files on the PC (python tools/release.py) and press “Upload firmware”.</td></tr>';
}

function showHistory() {
  const filter = $('history-filter'), chosen = filter.value || 'all';
  const rooms = [...new Set(history.map((h) => h.room).filter(Boolean))].sort(), types = [...new Set(history.map((h) => h.type).filter(Boolean))].sort();
  filter.innerHTML = '<option value="all">everything</option>' + rooms.map((r) => `<option value="room:${esc(r)}">sensor ${esc(r)}</option>`).join('')
    + types.map((t) => `<option value="type:${esc(t)}">firmware ${esc(typeLabel(t))}</option>`).join('');
  filter.value = [...filter.options].some((o) => o.value === chosen) ? chosen : 'all';
  const list = filteredHistory();
  $('history-rows').innerHTML = list.slice(0, SHOWN_HISTORY).map(historyRow).join('') || '<tr class="empty"><td colspan="6">Nothing has happened yet.</td></tr>';
  $('history-hint').textContent = list.length > SHOWN_HISTORY ? `The newest ${SHOWN_HISTORY} of ${list.length} entries. The CSV export has all of them.` : '';
  $('history-csv').disabled = !list.length;
}
function filteredHistory() {
  const [kind, value] = ($('history-filter').value || 'all').split(/:(.*)/);
  return history.filter((h) => kind === 'all' || h[kind] === value).reverse();
}
function historyRow(h) {
  const cls = h.event === 'update_failed' || h.event === 'reject' ? 'err' : h.event === 'update_ok' || h.event === 'approve' ? 'ok' : h.event === 'revoke' ? 'warn' : '';
  const firmware = h.type ? `${esc(typeLabel(h.type))} ${esc(h.version || '')}${h.from ? `<span class="sub">from ${esc(h.from)}</span>` : ''}` : '–';
  return `<tr><td class="nowrap">${esc(when(h.t))}</td><td>${esc(h.by)}</td><td>${badge(cls, EVENTS[h.event] || h.event)}</td><td>${firmware}</td><td>${h.room ? esc(h.room) : '–'}</td><td>${esc(h.detail || '')}</td></tr>`;
}
function historyCsv() {
  // a text that begins like a formula would be run by a spreadsheet
  const cell = (v) => { const t = String(v == null ? '' : v).replace(/^[=+\-@]/, "'$&"); return /[",\n]/.test(t) ? '"' + t.replace(/"/g, '""') + '"' : t; };
  const stamp = (t) => { const d = new Date(t * 1000), z = (n) => String(n).padStart(2, '0'); return `${d.getFullYear()}-${z(d.getMonth() + 1)}-${z(d.getDate())} ${z(d.getHours())}:${z(d.getMinutes())}:${z(d.getSeconds())}`; };
  const lines = ['time,account,event,type,version,from_version,sensor,details'];
  filteredHistory().forEach((h) => lines.push([stamp(h.t), h.by, EVENTS[h.event] || h.event, h.type, h.version, h.from, h.room, h.detail].map(cell).join(',')));
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob(['\ufeff' + lines.join('\r\n') + '\r\n'], { type: 'text/csv' }));
  a.download = `firmware-history-${stamp(now()).slice(0, 10)}.csv`;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 10000);
}

/* ---------- uploading a firmware into the store ---------- */

// A firmware says itself what it is: SENSORFW{type=...;version=...;chip=...;sensor=...;room=...}
function readMark(bytes) {
  const m = /SENSORFW\{([^}]{0,200})\}/.exec(new TextDecoder('latin1').decode(bytes));
  if (!m) return null;
  const o = {};
  m[1].split(';').forEach((p) => { const i = p.indexOf('='); if (i > 0) o[p.slice(0, i)] = p.slice(i + 1); });
  return o;
}
const fileName = (type, version) => `sensorfw-${type}-${version.replace(/\+/g, '-dev').replace(/[^A-Za-z0-9._-]/g, '_')}.bin`;

async function examine(file) {
  const r = { name: file.name, file, problem: '' };
  if (file.size < 100000 || file.size > 8 * 1048576) { r.problem = 'not the size of a firmware'; return r; }
  const bytes = new Uint8Array(await file.arrayBuffer()), mark = readMark(bytes);
  if (!mark || !mark.type || !mark.version) { r.problem = 'not a firmware of these sensors (v1.4.0 or newer)'; return r; }
  Object.assign(r, { type: mark.type, version: mark.version, chip: mark.chip || '', sensor: mark.sensor || '', size: file.size });
  if (!/^[a-z0-9]+(-[a-z0-9]+)+$/.test(mark.type) || mark.type.length > 40 || !/^[A-Za-z0-9.+-]{1,40}$/.test(mark.version)) { r.problem = 'its type or version is not readable'; return r; }
  if (mark.room) { r.problem = `a room build for “${mark.room}”: it has that room’s passwords inside. The store takes type builds (python tools/release.py).`; return r; }
  r.sha256 = window.fwSha256(bytes);
  const same = firmwareById(mark.type + '@' + mark.version);
  if (same) r.problem = same.sha256 === r.sha256 ? 'already in the store' : 'another file with this type and version is in the store already';
  return r;
}

async function uploadFiles(files) {
  busy('Reading the files…');
  let found;
  try { found = await Promise.all([...files].map(examine)); } finally { busy(''); }
  // the same type and version twice in one go: keep the first
  found.forEach((r, i) => { if (!r.problem && found.findIndex((o) => !o.problem && o.type === r.type && o.version === r.version) < i) r.problem = 'chosen twice'; });
  const good = found.filter((r) => !r.problem);
  const rows = found.map((r) => `<tr><td>${r.type ? `<strong>${esc(typeLabel(r.type))}</strong> ${esc(r.version)}` : ''}<span class="sub">${esc(r.name)}</span></td>
    <td>${r.problem ? badge('err', 'not taken') + `<span class="sub">${esc(r.problem)}</span>` : badge('ok', 'ready') + `<span class="sub">${esc(size(r.size))}${/\+$/.test(r.version) ? ' · a trial build (uncommitted changes)' : ''}</span>`}</td></tr>`).join('');
  const r = await openDialog({ title: 'Upload firmware', wide: true,
    html: `<table><tbody>${rows}</tbody></table>${good.length ? '<label>Release notes (optional): what is new in this version<textarea name="notes" maxlength="2000"></textarea></label><p class="hint">The files wait for approval after the upload. Nothing is sent to a sensor before that.</p>' : ''}`,
    buttons: [{ label: good.length ? 'Cancel' : 'Close', value: null }, ...(good.length ? [{ label: `Upload ${good.length} file${good.length === 1 ? '' : 's'}`, value: 'ok', primary: true }] : [])] });
  if (!r) return;
  const notes = (r.fields.notes || '').trim();
  try {
    await FS.mkdir(root, '', DIR).catch(() => {});
    await FS.mkdir(root, DIR, 'firmware').catch(() => {});
    for (const [i, f] of good.entries()) {
      busy(`Saving ${typeLabel(f.type)} ${f.version} on the box`, i / good.length);
      const file = fileName(f.type, f.version);
      await FS.upload(root, FW_DIR, file, f.file);
      await change((s) => {
        s.firmware = s.firmware.filter((x) => x.id !== f.type + '@' + f.version);
        s.firmware.push({ id: f.type + '@' + f.version, type: f.type, version: f.version, chip: f.chip, sensor: f.sensor, file, size: f.size, sha256: f.sha256,
          state: 'pending', sig: '', notes, uploaded_at: now(), uploaded_by: USER, decided_at: 0, decided_by: '', comment: '' });
      });
      await record('upload', { type: f.type, version: f.version, detail: `${size(f.size)}, SHA-256 ${f.sha256.slice(0, 16)}…` });
    }
    note(`${good.length} firmware file${good.length === 1 ? ' is' : 's are'} in the store and wait${good.length === 1 ? 's' : ''} for approval.`);
    tab = 'firmware';
  } catch (e) { note('The upload did not work: ' + e.message, true); } finally { busy(''); render(); }
}

/* ---------- approval ---------- */

const facts = (f) => `<dl class="facts"><dt>Firmware</dt><dd><strong>${esc(typeLabel(f.type))}</strong> ${esc(f.version)}</dd>
  <dt>File</dt><dd>${esc(f.file)} · ${esc(size(f.size))}</dd><dt>SHA-256</dt><dd class="mono">${esc(f.sha256)}</dd>
  <dt>Uploaded</dt><dd>${esc(when(f.uploaded_at))}, ${esc(f.uploaded_by)}</dd>${f.notes ? `<dt>Release notes</dt><dd>${esc(f.notes)}</dd>` : ''}</dl>`;

async function approve(f) {
  const trial = /\+$/.test(f.version) ? '<p class="warning">This is a trial build from uncommitted changes. Its source cannot be found again later.</p>' : '';
  const r = await openDialog({ title: 'Approve firmware', html: facts(f) + trial
    + '<label>Approval password<input name="password" type="password" autocomplete="off"></label><label>Comment (optional)<input name="comment" maxlength="200"></label>'
    + '<p class="hint">The password is the [store] key of secrets.ini on the PC; every sensor holds it too. It is used to sign this file and is not stored.</p>',
    buttons: [{ label: 'Cancel', value: null }, { label: 'Approve', value: 'ok', primary: true }],
    check: (v, fields) => {
      if (!fields.password) return 'The approval password is needed.';
      const id = window.fwHmacSha256(fields.password, KEY_ID_TEXT).slice(0, 8);
      if (store.key_id && store.key_id !== id) return 'That is not the approval password of this store.';
      const boards = Object.values(live).map((l) => l.info).filter((i) => i && i.key);
      if (!store.key_id && boards.length && !boards.some((i) => i.key === id)) return 'No sensor holds this approval password: they would all refuse this firmware.';
      return '';
    } });
  if (!r) return;
  const id = window.fwHmacSha256(r.fields.password, KEY_ID_TEXT).slice(0, 8);
  const sig = window.fwHmacSha256(r.fields.password, `${f.type}\n${f.version}\n${f.sha256}`);
  const comment = r.fields.comment.trim();
  await change((s) => {
    const x = s.firmware.find((y) => y.id === f.id);
    if (!x) throw new Error('This firmware is no longer in the store.');
    if (x.sha256 !== f.sha256) throw new Error('The file in the store was replaced meanwhile. Look at it again.');
    Object.assign(x, { state: 'approved', sig, decided_at: now(), decided_by: USER, comment });
    if (!s.key_id) s.key_id = id;
  });
  await record('approve', { type: f.type, version: f.version, detail: comment });
}

async function decide(f, state, title, label, event) {
  const r = await openDialog({ title, html: facts(f) + '<label>Reason<input name="comment" maxlength="200"></label>'
    + (state === 'revoked' ? '<p class="hint">The store no longer offers this firmware. A sensor that already runs it keeps it until another version is installed.</p>' : ''),
    buttons: [{ label: 'Cancel', value: null }, { label, value: 'ok', danger: true }] });
  if (!r) return;
  const comment = r.fields.comment.trim();
  await change((s) => {
    const x = s.firmware.find((y) => y.id === f.id);
    if (!x) throw new Error('This firmware is no longer in the store.');
    Object.assign(x, { state, sig: '', decided_at: now(), decided_by: USER, comment });
  });
  await record(event, { type: f.type, version: f.version, detail: comment });
}

async function editNotes(f) {
  const r = await openDialog({ title: 'Release notes', html: `<p><strong>${esc(typeLabel(f.type))}</strong> ${esc(f.version)}</p><label>What is new in this version<textarea name="notes" maxlength="2000">${esc(f.notes || '')}</textarea></label>`,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Save', value: 'ok', primary: true }] });
  if (!r) return;
  await change((s) => { const x = s.firmware.find((y) => y.id === f.id); if (x) x.notes = r.fields.notes.trim(); });
  await record('notes', { type: f.type, version: f.version });
}

async function remove(f) {
  if (!await confirmDialog('Delete firmware', facts(f) + '<p>The file is deleted from the box. The history keeps what happened with it.</p>', 'Delete', true)) return;
  await change((s) => {
    const x = s.firmware.find((y) => y.id === f.id);
    if (x && x.state === 'approved') throw new Error('An approved firmware is not deleted: withdraw its approval first.');
    s.firmware = s.firmware.filter((y) => y.id !== f.id);
  });
  await FS.remove(root, FW_DIR, [f.file]).catch(() => {});       // gone already: fine
  await record('delete', { type: f.type, version: f.version });
}

async function download(f) {
  const blob = await (await FS.open(root, FW_DIR, f.file)).blob();
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = f.file;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 10000);
}

async function versions(type) {
  for (;;) {
    const list = ofType(type), top = list.find((f) => f.state === 'approved');
    const rows = list.map((f) => {
      const [cls, word] = STATES[f.state] || ['', f.state];
      const acts = (f.state !== 'approved' ? `<button type="button" class="small primary" data-act="approve" data-id="${esc(f.id)}">Approve</button>` : '')
        + (f.state === 'pending' ? `<button type="button" class="small" data-act="reject" data-id="${esc(f.id)}">Reject</button>` : '')
        + (f.state === 'approved' ? `<button type="button" class="small" data-act="revoke" data-id="${esc(f.id)}">Withdraw</button>` : '')
        + `<button type="button" class="small" data-act="notes" data-id="${esc(f.id)}">Notes</button><button type="button" class="small" data-act="download" data-id="${esc(f.id)}">Download</button>`
        + (f.state !== 'approved' ? `<button type="button" class="small danger" data-act="delete" data-id="${esc(f.id)}">Delete</button>` : '');
      return `<tr><td class="nowrap"><strong>${esc(f.version)}</strong>${f === top ? '<span class="sub">the one sensors get</span>' : ''}${/\+$/.test(f.version) ? '<span class="sub">trial build</span>' : ''}</td>
        <td>${badge(cls, word)}${f.decided_at ? `<span class="sub">${esc(when(f.decided_at))}, ${esc(f.decided_by)}${f.comment ? ': ' + esc(f.comment) : ''}</span>` : ''}</td>
        <td>${esc(size(f.size))}<span class="sub mono" title="${esc(f.sha256)}">${esc(f.sha256.slice(0, 12))}…</span></td>
        <td class="nowrap">${esc(when(f.uploaded_at))}<span class="sub">${esc(f.uploaded_by)}</span></td><td class="notes">${esc(f.notes || '')}</td><td class="acts"><div>${acts}</div></td></tr>`;
    }).join('') || '<tr class="empty"><td colspan="6">No firmware of this type in the store.</td></tr>';
    const r = await openDialog({ title: `Versions: ${typeLabel(type)}`, wide: 'full',
      html: `<div class="scroll"><table><thead><tr><th>Version</th><th>State</th><th>File</th><th>Uploaded</th><th>Release notes</th><th></th></tr></thead><tbody>${rows}</tbody></table></div>`,
      buttons: [{ label: 'Close', value: null, primary: true }] });
    if (!r) return;
    const f = firmwareById(r.id);
    if (!f) continue;
    try {
      if (r.act === 'approve') await approve(f);
      else if (r.act === 'reject') await decide(f, 'rejected', 'Reject firmware', 'Reject', 'reject');
      else if (r.act === 'revoke') await decide(f, 'revoked', 'Withdraw approval', 'Withdraw approval', 'revoke');
      else if (r.act === 'notes') await editNotes(f);
      else if (r.act === 'delete') await remove(f);
      else if (r.act === 'download') await download(f);
    } catch (e) { await tell('That did not work', `<p>${esc(e.message)}</p>`); }
    render();
  }
}

function wiring(type) {
  const p = window.fwWiring(type);
  if (!p) return;
  tell(`Wiring: ${p.title}`, `<div class="wiring">${p.svg}</div>
    <table><thead><tr><th>Wire</th><th>Pin on the board</th><th>Pin of the sensor</th><th>What for</th></tr></thead><tbody>${p.rows.map((r) => `<tr><td>${r.colour ? `<span class="swatch" style="background:${r.colour}"></span>${esc(r.word)}` : '–'}</td>
      <td><strong>${esc(r.board)}</strong></td><td>${esc(r.part)}</td><td>${esc(r.what)}</td></tr>`).join('')}</tbody></table>
    <ul>${p.notes.map((t) => `<li>${esc(t)}</li>`).join('')}</ul>`, true);
}

/* ---------- sending a firmware to a sensor ---------- */

function sendTo(addr, f, blob, force, onProgress) {
  return new Promise((resolve, reject) => {
    const q = new URLSearchParams({ type: f.type, version: f.version, sha256: f.sha256, sig: f.sig });
    if (force) q.set('force', '1');
    const x = new XMLHttpRequest();
    x.open('POST', urlOf(addr, '/update?' + q));
    x.timeout = 180000;
    x.upload.onprogress = (e) => { if (e.lengthComputable) onProgress(e.loaded / e.total); };
    x.onload = () => {
      let j = {};
      try { j = JSON.parse(x.responseText); } catch (_) { /* no JSON */ }
      if (x.status === 200 && j.ok) resolve(j); else reject(new Error(j.error || 'the sensor answered HTTP ' + x.status));
    };
    x.onerror = () => reject(new Error('the connection to the sensor broke'));
    x.ontimeout = () => reject(new Error('the sensor did not answer in time'));
    const form = new FormData();
    form.append('firmware', blob, 'firmware.bin');
    x.send(form);
  });
}
// After an update the board restarts: wait until it answers with the new firmware
async function waitBack(addr, f) {
  const end = Date.now() + 90000;
  let last = 'it did not answer';
  await new Promise((ok) => setTimeout(ok, 4000));
  while (Date.now() < end) {
    try {
      const i = await fetchInfo(addr, 2500);
      if (i.version === f.version && i.type === f.type && i.uptime < 300) return i;
      last = `it answers with ${i.version}`;
    } catch (_) { last = 'it did not answer'; }
    await new Promise((ok) => setTimeout(ok, 2000));
  }
  throw new Error(`the sensor did not come back with ${f.version} within 90 seconds (${last})`);
}
// One sensor, with the steps shown through ui. Writes the history; returns true when it worked.
async function runUpdate(room, f, force, ui) {
  const known = store.sensors[room], from = (live[room] && live[room].info && live[room].info.version) || (known && known.version) || '';
  let failure = '';
  try {
    if (!known) throw new Error('the address of this sensor is not known');
    const fresh = firmwareById(f.id);
    if (!fresh || fresh.state !== 'approved' || !fresh.sig) throw new Error('this firmware is not approved');
    ui.step(`${room}: reading ${f.version} from the box`);
    const blob = await (await FS.open(root, FW_DIR, fresh.file)).blob();
    if (window.fwSha256(new Uint8Array(await blob.arrayBuffer())) !== fresh.sha256) throw new Error('the file on the box is not the one that was approved (its SHA-256 differs)');
    ui.step(`${room}: sending it to ${known.addr}`);
    await sendTo(known.addr, fresh, blob, force, ui.progress);
    ui.step(`${room}: waiting for the sensor to restart`);
    live[room] = { info: await waitBack(known.addr, fresh), at: now() };
  } catch (e) { failure = e.message; }
  try {
    await record(failure ? 'update_failed' : 'update_ok', { room, type: f.type, version: f.version, from, detail: failure });
    await remember();
  } catch (e) { note('The history on the box could not be written: ' + e.message, true); }
  return failure;
}

async function updateOne(room, f, force) {
  const v = sensorView(room), c = cmpVersion(v.version, f.version);
  const warn = (force ? `<p class="warning">This changes the firmware type from ${esc(typeLabel(v.type))} to ${esc(typeLabel(f.type))}. Do it only when the other sensor is wired to the board.</p>` : '')
    + (c === 1 ? '<p class="warning">This is an older version than the one running.</p>' : '')
    + (c === 0 && !force ? '<p class="hint">The sensor runs this version already: it is installed once more.</p>' : '');
  if (!await confirmDialog(`Update ${room}`, `<dl class="facts"><dt>Sensor</dt><dd><strong>${esc(room)}</strong> (${esc(v.known.addr)})</dd><dt>Running</dt><dd>${esc(v.version || 'unknown')}</dd>
    <dt>New</dt><dd><strong>${esc(f.version)}</strong> · ${esc(typeLabel(f.type))}</dd>${f.notes ? `<dt>Release notes</dt><dd>${esc(f.notes)}</dd>` : ''}</dl>${warn}
    <p class="hint">The sensor stops measuring for about half a minute and restarts. Keep this window open until it is done.</p>`, 'Update')) return;
  working = true;
  const ui = openProgress(`Updating ${room}`);
  const failure = await runUpdate(room, f, force, ui);
  working = false;
  render();
  await ui.finish(!failure, failure ? `Failed: ${failure}. The sensor keeps the firmware it had.` : `${room} now runs ${f.version}.`);
  render();
}

async function updateAll(type) {
  const f = latestApproved(type), rooms = roomNames().map(sensorView).filter((v) => v.type === type && v.canUpdate).map((v) => v.room);
  if (!f || !rooms.length) return;
  if (!await confirmDialog(`Update ${rooms.length} sensor${rooms.length === 1 ? '' : 's'}`, `<p>${esc(typeLabel(type))} <strong>${esc(f.version)}</strong> goes to: <strong>${esc(rooms.join(', '))}</strong>.</p>
    <p class="hint">One after the other. Each stops measuring for about half a minute. Keep this window open until it is done.</p>`, 'Update all')) return;
  working = true;
  const ui = openProgress(`Updating ${typeLabel(type)}`), failed = [];
  for (const room of rooms) { const failure = await runUpdate(room, f, false, ui); if (failure) { failed.push(room); ui.step(`${room}: failed: ${failure}`); } }
  working = false;
  render();
  await ui.finish(!failed.length, failed.length ? `${rooms.length - failed.length} of ${rooms.length} updated. Failed: ${failed.join(', ')}.` : `All ${rooms.length} now run ${f.version}.`);
  render();
}

async function identify(room) {
  const known = store.sensors[room];
  try {
    const r = await fetch(urlOf(known.addr, '/identify'), { method: 'POST' });
    if (!r.ok) throw new Error('HTTP ' + r.status);
    note(`${room} blinks its LED white for 10 seconds.`);
  } catch (e) { note(`${room} did not answer: ${e.message}`, true); }
}

async function sensorDetails(room) {
  for (;;) {
    const v = sensorView(room), i = v.info, k = v.known;
    if (!k) return;
    // what can be installed by hand: every approved firmware for this chip
    const choices = store.firmware.filter((f) => f.state === 'approved' && chipOf(f.type) === chipOf(v.type)).sort((a, b) => (a.type === b.type ? byVersionDown(a, b) : a.type === v.type ? -1 : b.type === v.type ? 1 : a.type.localeCompare(b.type)));
    const past = history.filter((h) => h.room === room).slice(-8).reverse();
    const r = await openDialog({ title: `Sensor ${room}`, wide: true,
      html: `<dl class="facts"><dt>State</dt><dd>${v.badges.map((b) => badge(b[0], b[1], b[2])).join(' ')}</dd>
        <dt>Firmware</dt><dd>${esc(v.version || 'unknown')} · ${esc(v.type ? typeLabel(v.type) : 'unknown')}${i ? ` · ${i.build === 'room' ? 'a room build from the PC' : 'a file from the store'}` : ''}</dd>
        <dt>Address</dt><dd class="mono">${boardLink(k.addr)}${i ? ' · ' + esc(i.mac) : ''}</dd>
        ${i ? `<dt>WiFi</dt><dd>${i.rssi} dBm</dd><dt>Running for</dt><dd>${esc(span(i.uptime))}</dd><dt>Broker</dt><dd>${i.mqtt ? 'connected' : 'not connected'}</dd><dt>Free memory</dt><dd>${Math.round(i.heap / 1024)} KB</dd>` : ''}
        ${nas[room] && nas[room].time ? `<dt>Last value on the box</dt><dd>${esc(ago(nas[room].time))}</dd>` : ''}</dl>
        ${i && choices.length && !v.blocked ? `<h3>Install a version by hand</h3><div class="row"><select name="pick" aria-label="Version">${choices.map((f) => `<option value="${esc(f.id)}">${esc(f.version)} · ${esc(typeLabel(f.type))}${f.type !== v.type ? ' (another sensor type)' : ''}</option>`).join('')}</select>
          <button type="button" class="small" data-act="install" data-id="">Install</button></div>` : ''}
        <h3>Last steps</h3><table><tbody>${past.map(historyRow).join('') || '<tr class="empty"><td>Nothing yet.</td></tr>'}</tbody></table>`,
      buttons: [{ label: 'Remove from the list', value: 'forget', danger: true }, ...(i ? [{ label: 'Blink its LED', value: 'identify' }] : []),
        ...(v.type ? [{ label: 'Wiring', value: 'wiring' }] : []), { label: 'Close', value: null, primary: true }] });
    if (!r) return;
    if (r.value === 'identify') { await identify(room); continue; }
    if (r.value === 'wiring') { wiring(v.type); return; }
    if (r.value === 'forget') {
      if (!await confirmDialog('Remove sensor', `<p><strong>${esc(room)}</strong> is taken off the list and stays hidden. Settings has “Show hidden sensors again”.</p>`, 'Remove', true)) continue;
      try { await change((s) => { delete s.sensors[room]; if (!s.hidden.includes(room)) s.hidden.push(room); }); delete live[room]; await record('forget', { room }); } catch (e) { note(e.message, true); }
      render();
      return;
    }
    if (r.act === 'install') {
      const f = firmwareById(r.fields.pick);
      if (f) await updateOne(room, f, f.type !== v.type);
    }
  }
}

/* ---------- settings ---------- */

async function settings() {
  const r = await openDialog({ title: 'Settings',
    html: `<label>Where the store is kept on the box<select name="root">${roots.map((x) => `<option value="${esc(x.name)}"${x.name === root ? ' selected' : ''}>${esc(x.name)}${x.home ? ' (your personal folder)' : ''}${x.ro ? ' (read only)' : ''}</option>`).join('')}</select></label>
      <p class="hint">The store is the folder “${DIR}” there. Pick a folder other accounts reach too if more than one person works with it.</p>
      <label>Network of the sensors (first three numbers)<input name="net" value="${esc(network())}" placeholder="192.168.1"></label>
      <label>Add a sensor by its address<input name="addr" placeholder="192.168.1.77"></label>
      ${store.hidden.length ? `<p class="hint">Hidden: ${esc(store.hidden.join(', '))}</p><button type="button" class="small" data-act="unhide" data-id="">Show hidden sensors again</button>` : ''}
      <h3>Approval password</h3>
      <p class="hint">${store.key_id ? 'This store approves with one approval password. After changing it on the sensors (new [store] key in secrets.ini, every board updated from the PC), reset it here: every approved firmware then has to be approved again.' : 'Set with the first approval.'}</p>
      ${store.key_id ? '<button type="button" class="small danger" data-act="reset-key" data-id="">Reset the approval password…</button>' : ''}`,
    buttons: [{ label: 'Cancel', value: null }, { label: 'Save', value: 'ok', primary: true }],
    check: async (v, f) => {
      if (f.net.trim() && !NET_RE.test(f.net.trim())) return 'Network: three numbers with dots, like 192.168.1';
      if (!f.addr.trim()) return '';
      if (!/^[A-Za-z0-9.-]+(:\d+)?$/.test(f.addr.trim())) return 'That is not an address.';
      try { f.info = await fetchInfo(f.addr.trim(), 4000); } catch (_) { return 'No sensor answered at that address.'; }
      return '';
    } });
  if (!r) return;
  if (r.act === 'unhide') {
    try { await change((s) => { s.hidden = []; }); } catch (e) { note(e.message, true); }
    scannedFor = '';
    await tick(true);
    return;
  }
  if (r.act === 'reset-key') {
    if (!await confirmDialog('Reset the approval password', '<p>Every approved firmware goes back to “waiting for approval” and has to be approved again with the new password. Nothing changes on the sensors.</p>', 'Reset', true)) return;
    try {
      await change((s) => { s.key_id = ''; s.firmware.forEach((f) => { if (f.state === 'approved') Object.assign(f, { state: 'pending', sig: '' }); }); });
      await record('key_reset', {});
    } catch (e) { note(e.message, true); }
    render();
    return;
  }
  keep.set('net', r.fields.net.trim());
  const addr = r.fields.addr.trim();
  try {
    if (r.fields.root !== root) { keep.set('root', r.fields.root); root = r.fields.root; live = {}; await loadStore(); }
    if (addr) {
      const info = await fetchInfo(addr, 4000);
      await change((s) => { s.sensors[info.room] = { addr, type: info.type, version: info.version, chip: info.chip, sensor: info.sensor, seen: now() }; });
      live[info.room] = { info, at: now() };
      note(`Added ${info.room} at ${addr}.`);
    }
  } catch (e) { note('That did not work: ' + e.message, true); }
  scannedFor = '';
  await tick(true);
}

/* ---------- start ---------- */

$('tabs').addEventListener('click', (e) => { const t = e.target.dataset.tab; if (t) { tab = t; keep.set('tab', t); render(); } });
$('chips').addEventListener('click', (e) => { const t = e.target.dataset.go; if (t) { tab = t; render(); } });
$('find').addEventListener('click', findSensors);
$('settings').addEventListener('click', settings);
$('upload').addEventListener('click', () => $('file').click());
$('file').addEventListener('change', () => { const files = [...$('file').files]; $('file').value = ''; if (files.length) uploadFiles(files); });
$('history-filter').addEventListener('change', showHistory);
$('history-csv').addEventListener('click', historyCsv);
$('sensor-rows').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-act]');
  if (!b) return;
  const room = b.dataset.room;
  if (b.dataset.act === 'update') { const f = sensorView(room).target; if (f) updateOne(room, f, false); }
  else if (b.dataset.act === 'sensor') sensorDetails(room);
  else if (b.dataset.act === 'hide') change((s) => { if (!s.hidden.includes(room)) s.hidden.push(room); }).then(render, (e) => note(e.message, true));
});
$('type-rows').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-act]');
  if (!b) return;
  if (b.dataset.act === 'versions') versions(b.dataset.type);
  else if (b.dataset.act === 'wiring') wiring(b.dataset.type);
  else if (b.dataset.act === 'update-all') updateAll(b.dataset.type);
});

// One look round: the rooms the box knows, what their boards answer, and a
// search for the boards that did not
async function tick(now_) {
  if (now_ !== true && (document.hidden || working || dlg.open)) return;
  await readNas();
  await pollAll();
  await autoFind();
}

(async () => {
  if (!FS) {
    ['find', 'upload', 'settings'].forEach((id) => { $(id).disabled = true; });
    note(NO_ACCESS, true);
    render();
    return;
  }
  if (['sensors', 'firmware', 'history'].includes(keep.get('tab'))) tab = keep.get('tab');
  try {
    roots = await FS.roots();
    const wanted = keep.get('root');
    root = (roots.find((r) => r.name === wanted) || roots.find((r) => r.home) || roots[0] || {}).name || null;
    if (!root) throw new Error('this account has no folder on the box');
    await loadStore();
  } catch (e) {
    ['find', 'upload'].forEach((id) => { $(id).disabled = true; });
    note('The store on the box could not be read: ' + e.message, true);
    render();
    return;
  }
  if (location.protocol === 'https:') note('ShareOS is open over HTTPS. A browser then does not let this page talk to the sensors, which only speak HTTP: open ShareOS with http:// in the home network to see and update them.', true);
  render();
  await tick(true);
  setInterval(tick, POLL_MS);
  document.addEventListener('visibilitychange', tick);
})();
