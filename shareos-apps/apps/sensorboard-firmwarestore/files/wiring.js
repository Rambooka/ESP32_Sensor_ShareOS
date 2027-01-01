'use strict';

/**
 * Wiring pictures in the breadboard style, drawn as SVG.
 *
 *   fwWiring(type) -> { title, svg, rows, notes } or null for a type it does not know
 *
 * type is a firmware type, "<chip>-<sensor>" (esp32s3-dht11). The picture is
 * made from two tables: the pin rows of each board and the pins of each
 * sensor. The firmware uses the same GPIOs on every board: data or SDA on
 * GPIO 4, SCL on GPIO 5.
 */
(function () {
  // Boards seen from above, pins from top to bottom. use: where the four nets
  // are, as [row, index]. checked: the rows were compared with a real board.
  const BOARDS = {
    esp32s3: {
      name: 'ESP32-S3 dev kit (N16R8)', chip: 'ESP32-S3', width: 150, usb: 'top', sockets: 2, checked: true,
      left: ['GND', 'GND', '19', '20', '21', '47', '48', '45', '0', '35', '36', '37', '38', '39', '40', '41', '42', '2', '1', 'RX', 'TX', 'GND'],
      right: ['GND', '5V', '14', '13', '12', '11', '10', '9', '46', '3', '8', '18', '17', '16', '15', '7', '6', '5', '4', 'RST', '3V3', '3V3'],
      use: { v: ['right', 21], g: ['right', 0], d4: ['right', 18], d5: ['right', 17] }
    },
    esp32c3: {
      name: 'ESP32-C3 SuperMini', chip: 'ESP32-C3', width: 96, usb: 'top', sockets: 1, checked: false,
      left: ['5', '6', '7', '8', '9', '10', '20', '21'],
      right: ['5V', 'GND', '3V3', '4', '3', '2', '1', '0'],
      use: { v: ['right', 2], g: ['right', 1], d4: ['right', 3], d5: ['left', 0] }
    },
    esp32: {
      name: 'ESP32 dev board, 38 pin (ESP-WROOM-32)', chip: 'ESP32', width: 140, usb: 'bottom', sockets: 1, checked: false,
      left: ['3V3', 'EN', 'VP', 'VN', '34', '35', '32', '33', '25', '26', '27', '14', '12', 'GND', '13', 'D2', 'D3', 'CMD', '5V'],
      right: ['GND', '23', '22', 'TX', 'RX', '21', 'GND', '19', '18', '5', '17', '16', '4', '0', '2', '15', 'D1', 'D0', 'CLK'],
      use: { v: ['left', 0], g: ['right', 0], d4: ['right', 12], d5: ['right', 9] }
    },
    esp8266: {
      name: 'NodeMCU V3 (ESP8266)', chip: 'ESP8266', width: 140, usb: 'bottom', sockets: 1, checked: false,
      left: ['A0', 'RSV', 'RSV', 'SD3', 'SD2', 'SD1', 'CMD', 'SD0', 'CLK', 'GND', '3V3', 'EN', 'RST', 'GND', 'VIN'],
      right: ['D0', 'D1', 'D2', 'D3', 'D4', '3V3', 'GND', 'D5', 'D6', 'D7', 'D8', 'RX', 'TX', 'GND', '3V3'],
      use: { v: ['right', 5], g: ['right', 6], d4: ['right', 2], d5: ['right', 1] },
      gpio: { d4: 'D2 (GPIO 4)', d5: 'D1 (GPIO 5)' }
    }
  };

  // Sensors: the four pins from left to right with the grille (or the chips) facing you
  const PARTS = {
    'am2302': { name: 'AM2302 / DHT22', bare: true, body: '#f2f1ec', edge: '#b9b6aa', ink: '#4a4a44',
      pins: ['VCC', 'DATA', 'not used', 'GND'], nets: ['v', 'd4', null, 'g'] },
    'dht11': { name: 'DHT11', bare: true, body: '#2f8fd8', edge: '#1c6cae', ink: '#0f3d63',
      pins: ['VCC', 'DATA', 'not used', 'GND'], nets: ['v', 'd4', null, 'g'] },
    'aht20-bmp280': { name: 'AHT20+BMP280 module', bare: false, body: '#6b3fa0', edge: '#4c2a78', ink: '#ffffff',
      pins: ['VDD', 'SDA', 'GND', 'SCL'], nets: ['v', 'd4', 'g', 'd5'] }
  };

  const NETS = {
    v: { colour: '#d8262c', edge: '#8f1216', word: 'red', what: '3.3 V power' },
    g: { colour: '#26262a', edge: '#000000', word: 'black', what: 'ground' },
    d4: { colour: '#2b78e4', edge: '#134c9e', word: 'blue', what: 'data' },
    d5: { colour: '#e8a900', edge: '#9a6f00', word: 'yellow', what: 'I2C clock' }
  };

  const PITCH = 14, BX = 96, BY = 34, EDGE = 30;     // pin pitch, board corner, pins start this far from the board's ends
  const BBX = 468, BBY = 150, COLS = 16, FIRST = 6;  // breadboard corner, its columns, the sensor's first column
  const n = (x) => Math.round(x * 10) / 10;
  const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
  const hole = (col, row) => [BBX + 22 + col * PITCH, BBY + 20 + row * PITCH + (row > 4 ? 14 : 0)];

  function drawBoard(b, used) {
    const rows = Math.max(b.left.length, b.right.length), h = rows * PITCH + 2 * EDGE, w = b.width;
    let o = `<rect x="${BX}" y="${BY}" width="${w}" height="${h}" rx="6" fill="#1d1d20" stroke="#000" stroke-width="1"/>`;
    // the radio module with its antenna end away from the USB socket
    const my = b.usb === 'bottom' ? BY + 10 : BY + h - 10 - Math.min(96, h - 70);
    const mh = Math.min(96, h - 70), mx = BX + 30, mw = w - 60;
    o += `<rect x="${mx}" y="${my}" width="${mw}" height="${mh}" rx="2" fill="#c9ccd2" stroke="#8a8d94"/>`;
    o += `<text x="${BX + w / 2}" y="${my + mh / 2 + 3}" text-anchor="middle" font-size="9" fill="#555961">${esc(b.chip)}</text>`;
    // USB sockets stick out a little
    const uy = b.usb === 'bottom' ? BY + h - 20 : BY - 6;
    for (let i = 0; i < b.sockets; i++) {
      const ux = BX + w / 2 + (b.sockets === 2 ? (i ? 6 : -40) : -17);
      o += `<rect x="${ux}" y="${uy}" width="34" height="26" rx="3" fill="#b9bdc5" stroke="#7d8189"/>`;
    }
    o += `<text x="${BX + w / 2}" y="${b.usb === 'bottom' ? BY + h + 20 : BY - 12}" text-anchor="middle" font-size="9" fill="#6d6d66">USB</text>`;
    const at = {};
    let names = '';
    for (const side of ['left', 'right']) {
      b[side].forEach((label, i) => {
        const x = side === 'left' ? BX + 9 : BX + w - 9, y = BY + EDGE + i * PITCH + PITCH / 2;
        const net = used[side + i];
        o += `<rect x="${x - 4}" y="${y - 4}" width="8" height="8" rx="1" fill="${net ? '#ffd766' : '#c9a544'}" stroke="#7a6320" stroke-width=".6"/>`;
        names += `<text x="${side === 'left' ? BX - 8 : BX + w + 8}" y="${y + 3.2}" text-anchor="${side === 'left' ? 'end' : 'start'}" font-size="9.5"`
          + ` fill="${net ? '#1f1f1c' : '#8b8b83'}"${net ? ' font-weight="700" stroke="#f8f8f5" stroke-width="3.5" paint-order="stroke" stroke-linejoin="round"' : ''}>${esc(label)}</text>`;
        at[side + i] = [x, y];
      });
    }
    return { svg: o, names, at, height: h };
  }

  function drawBreadboard() {
    let o = `<rect x="${BBX}" y="${BBY}" width="${COLS * PITCH + 30}" height="${10 * PITCH + 40}" rx="6" fill="#ebe8de" stroke="#c6c2b4"/>`;
    o += `<rect x="${BBX + 8}" y="${BBY + 20 + 5 * PITCH - 3}" width="${COLS * PITCH + 14}" height="8" rx="2" fill="#dcd8cb"/>`;
    for (let c = 0; c < COLS; c++) for (let r = 0; r < 10; r++) { const [x, y] = hole(c, r); o += `<circle cx="${x}" cy="${y}" r="2.1" fill="#7f7c71"/>`; }
    return o;
  }

  function drawPart(p) {
    const [x0, y0] = hole(FIRST, 0), x3 = hole(FIRST + 3, 0)[0];
    let o = '';
    // legs into the first row of the breadboard
    for (let i = 0; i < 4; i++) { const x = x0 + i * PITCH; o += `<line x1="${x}" y1="${y0 - 30}" x2="${x}" y2="${y0}" stroke="#a9adb4" stroke-width="2.2" stroke-linecap="round"/>`; }
    if (p.bare) {
      const bx = x0 - 14, bw = x3 - x0 + 28, by = y0 - 104, bh = 78;
      o += `<rect x="${bx}" y="${by}" width="${bw}" height="${bh}" rx="5" fill="${p.body}" stroke="${p.edge}" stroke-width="1.2"/>`;
      for (let r = 0; r < 4; r++) for (let c = 0; c < 4; c++)
        o += `<rect x="${n(bx + 9 + c * ((bw - 18 - 9) / 3))}" y="${by + 9 + r * 13}" width="9" height="7" rx="2" fill="${p.ink}" opacity=".55"/>`;
      for (let i = 0; i < 4; i++) o += `<text x="${x0 + i * PITCH}" y="${by + bh - 5}" text-anchor="middle" font-size="8" fill="${p.ink}">${i + 1}</text>`;
      o += `<text x="${(x0 + x3) / 2}" y="${by - 8}" text-anchor="middle" font-size="11" font-weight="700" fill="#3c3c37">${esc(p.name)}</text>`;
      // pull-up: a resistor lying slanted from the VCC column (row 4) to the DATA column (row 2)
      const [rx, ry] = hole(FIRST, 3), [sx, sy] = hole(FIRST + 1, 1);
      const mx = (rx + sx) / 2, my = (ry + sy) / 2, turn = n(Math.atan2(sy - ry, sx - rx) * 180 / Math.PI);
      o += `<line x1="${rx}" y1="${ry}" x2="${sx}" y2="${sy}" stroke="#a9adb4" stroke-width="2" stroke-linecap="round"/>`;
      o += `<g transform="translate(${mx} ${my}) rotate(${turn})"><rect x="-10" y="-4.5" width="20" height="9" rx="4" fill="#e3c9a0" stroke="#9c7b45" stroke-width=".8"/>`
        + '<rect x="-6.5" y="-4.5" width="2" height="9" fill="#e0c000"/><rect x="-3" y="-4.5" width="2" height="9" fill="#7d3fb0"/><rect x=".5" y="-4.5" width="2" height="9" fill="#d8262c"/><rect x="5" y="-4.5" width="1.6" height="9" fill="#b08d2c"/></g>';
      o += `<circle cx="${rx}" cy="${ry}" r="2" fill="#8d9096"/><circle cx="${sx}" cy="${sy}" r="2" fill="#8d9096"/>`;
      const [lx, ly] = hole(FIRST + 5, 2);
      o += `<line x1="${mx + 9}" y1="${my}" x2="${lx + 2}" y2="${ly}" stroke="#8b8b83" stroke-width=".8" stroke-dasharray="3 2"/>`;
      o += `<text x="${lx + 6}" y="${ly - 2}" font-size="9.5" font-weight="700" fill="#3c3c37" stroke="#ebe8de" stroke-width="3" paint-order="stroke">pull-up resistor</text>`
        + `<text x="${lx + 6}" y="${ly + 9}" font-size="9.5" fill="#3c3c37" stroke="#ebe8de" stroke-width="3" paint-order="stroke">4.7 k – 10 k</text>`;
    } else {
      const bx = x0 - 24, bw = x3 - x0 + 48, by = y0 - 104, bh = 78;
      o += `<rect x="${bx}" y="${by}" width="${bw}" height="${bh}" rx="4" fill="${p.body}" stroke="${p.edge}" stroke-width="1.2"/>`;
      o += `<rect x="${bx + 12}" y="${by + 9}" width="20" height="18" rx="2" fill="#d9dbe0" stroke="#8a8d94"/><rect x="${bx + bw - 34}" y="${by + 10}" width="16" height="16" rx="1" fill="#2a2a2e"/>`;
      p.pins.forEach((t, i) => {
        const px = x0 + i * PITCH;
        o += `<rect x="${px - 4}" y="${by + bh - 11}" width="8" height="8" rx="1" fill="#ffd766" stroke="#7a6320" stroke-width=".6"/>`;
        o += `<text x="${px + 3}" y="${by + bh - 15}" font-size="9" font-weight="700" fill="${p.ink}" transform="rotate(-90 ${px + 3} ${by + bh - 15})">${esc(t)}</text>`;
      });
      o += `<text x="${(x0 + x3) / 2}" y="${by - 8}" text-anchor="middle" font-size="11" font-weight="700" fill="#3c3c37">${esc(p.name)}</text>`;
    }
    return o;
  }

  function fwWiring(type) {
    const cut = String(type).indexOf('-');
    const b = BOARDS[String(type).slice(0, cut)], p = PARTS[String(type).slice(cut + 1)];
    if (cut < 0 || !b || !p) return null;

    const used = {};
    p.nets.forEach((net) => { if (net) used[b.use[net][0] + b.use[net][1]] = net; });
    const board = drawBoard(b, used);
    const H = Math.max(board.height + 2 * BY + 14, 440), W = 760;

    let wires = '', legend = '';
    const rows = [];
    p.nets.forEach((net, i) => {
      if (!net) { rows.push({ colour: null, word: '', board: 'not connected', part: `pin ${i + 1}`, what: p.pins[i] }); return; }
      const [side, index] = b.use[net], [px, py] = board.at[side + index], [hx, hy] = hole(FIRST + i, 4), c = NETS[net];
      const label = (b.gpio && b.gpio[net]) || (net === 'd4' ? `${b[side][index]} (GPIO 4)` : net === 'd5' ? `${b[side][index]} (GPIO 5)` : b[side][index]);
      // leave the board sideways, come up into the hole from below
      const d = `M${px} ${py} C${n(px + (side === 'left' ? 200 : 130))} ${py}, ${n(hx - 30 + i * 12)} ${n(hy + 150)}, ${hx} ${hy}`;
      wires += `<path d="${d}" fill="none" stroke="${c.edge}" stroke-width="5.6" stroke-linecap="round"/><path d="${d}" fill="none" stroke="${c.colour}" stroke-width="3.6" stroke-linecap="round"/>`;
      wires += `<circle cx="${px}" cy="${py}" r="2.6" fill="${c.edge}"/><circle cx="${hx}" cy="${hy}" r="2.6" fill="${c.edge}"/>`;
      const what = net === 'd4' ? (p.bare ? 'data' : 'I2C data') : c.what;
      rows.push({ colour: c.colour, word: c.word, board: label, part: p.bare ? `pin ${i + 1} (${p.pins[i]})` : p.pins[i], what });
    });
    rows.filter((r) => r.colour).forEach((r, i) => {
      const y = BBY + 10 * PITCH + 66 + i * 17;
      legend += `<line x1="${BBX}" y1="${y - 3}" x2="${BBX + 26}" y2="${y - 3}" stroke="${r.colour}" stroke-width="3.6" stroke-linecap="round"/>`;
      legend += `<text x="${BBX + 34}" y="${y}" font-size="10.5" fill="#3c3c37"><tspan font-weight="700">${esc(r.board)}</tspan> → ${esc(r.part)}</text>`;
    });

    const title = `${b.name} with ${p.name}`;
    const svg = `<svg viewBox="0 0 ${W} ${H}" role="img" aria-label="${esc('Wiring: ' + title)}" font-family="system-ui, -apple-system, 'Segoe UI', Roboto, sans-serif">`
      + `<rect width="${W}" height="${H}" rx="10" fill="#f8f8f5"/>`
      + board.svg + drawBreadboard() + drawPart(p) + wires + board.names + legend
      + `<text x="${BX + b.width / 2}" y="${H - 10}" text-anchor="middle" font-size="10.5" font-weight="700" fill="#3c3c37">${esc(b.name)}</text>`
      + '</svg>';

    const notes = ['Power the sensor from 3V3, never from 5V: its data line would then sit at 5 V, which the chip does not take.'];
    if (p.bare) {
      notes.push('Pins are counted from the left with the grille facing you. Pin 3 stays empty.');
      notes.push('A bare sensor needs the pull-up resistor (4.7 kΩ to 10 kΩ) between pin 1 and pin 2. A sensor on a small board with three pins (S, +, −) has it already: wire S to GPIO 4, + to 3V3, − to GND.');
    } else {
      notes.push('The order of the four pads differs between modules: go by the names printed on yours.');
      notes.push('Without the pressure chip answering, temperature and humidity are still sent.');
    }
    if (b.gpio) notes.push('On the NodeMCU, GPIO 4 is the pin marked D2 and GPIO 5 the pin marked D1.');
    if (!b.checked) notes.push('The pin rows of this board are drawn from its usual layout and were not checked on a real board. Copies differ: go by the labels printed on your board.');
    return { title, svg, rows, notes };
  }

  window.fwWiring = fwWiring;
})();
