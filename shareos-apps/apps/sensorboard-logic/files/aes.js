'use strict';

/**
 * AES-128 in counter mode, in plain JavaScript.
 *
 * The box serves apps over plain HTTP on the home network, and there a browser
 * does not offer crypto.subtle. The rules for a sensor board are a few hundred
 * bytes, so speed does not matter.
 *
 *   slAesCtr(key, counter, bytes) -> Uint8Array
 *     key, counter: Uint8Array of 16 bytes; the counter is the first counter
 *     block and is counted up as one big number, as mbedtls does on the board.
 *     Encrypting and decrypting are the same call.
 */
(() => {
  const rotl = (x, n) => ((x << n) | (x >> (8 - n))) & 0xff;
  const xtime = (x) => ((x << 1) ^ (x & 0x80 ? 0x1b : 0)) & 0xff;

  // the S-box, worked out instead of typed in
  const sbox = new Uint8Array(256);
  let p = 1, q = 1;
  do {
    p = (p ^ (p << 1) ^ (p & 0x80 ? 0x1b : 0)) & 0xff;      // p times 3
    q = (q ^ (q << 1)) & 0xff;                               // q divided by 3
    q = (q ^ (q << 2)) & 0xff;
    q = (q ^ (q << 4)) & 0xff;
    if (q & 0x80) q ^= 0x09;
    sbox[p] = q ^ rotl(q, 1) ^ rotl(q, 2) ^ rotl(q, 3) ^ rotl(q, 4) ^ 0x63;
  } while (p !== 1);
  sbox[0] = 0x63;

  function expand(key) {
    const w = new Uint8Array(176);
    w.set(key);
    let rcon = 1;
    for (let i = 16; i < 176; i += 4) {
      let a = w[i - 4], b = w[i - 3], c = w[i - 2], d = w[i - 1];
      if (i % 16 === 0) {
        [a, b, c, d] = [sbox[b] ^ rcon, sbox[c], sbox[d], sbox[a]];
        rcon = xtime(rcon);
      }
      w[i] = w[i - 16] ^ a; w[i + 1] = w[i - 15] ^ b; w[i + 2] = w[i - 14] ^ c; w[i + 3] = w[i - 13] ^ d;
    }
    return w;
  }

  // one block of 16 bytes; byte i is row i % 4 of column i / 4
  function encryptBlock(w, block) {
    const s = Uint8Array.from(block), t = new Uint8Array(16);
    for (let i = 0; i < 16; i++) s[i] ^= w[i];
    for (let round = 1; round <= 10; round++) {
      for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++) t[4 * c + r] = sbox[s[4 * ((c + r) % 4) + r]];
      if (round < 10) {
        for (let c = 0; c < 4; c++) {
          const a0 = t[4 * c], a1 = t[4 * c + 1], a2 = t[4 * c + 2], a3 = t[4 * c + 3];
          s[4 * c] = xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3;
          s[4 * c + 1] = a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3;
          s[4 * c + 2] = a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3;
          s[4 * c + 3] = xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3);
        }
      } else {
        s.set(t);
      }
      for (let i = 0; i < 16; i++) s[i] ^= w[16 * round + i];
    }
    return s;
  }

  function aesCtr(key, counter, bytes) {
    if (key.length !== 16 || counter.length !== 16) throw new Error('AES-128 needs a key and a counter of 16 bytes');
    const w = expand(key), ctr = Uint8Array.from(counter), out = new Uint8Array(bytes.length);
    for (let at = 0; at < bytes.length; at += 16) {
      const stream = encryptBlock(w, ctr);
      for (let i = 0; i < 16 && at + i < bytes.length; i++) out[at + i] = bytes[at + i] ^ stream[i];
      for (let i = 15; i >= 0; i--) { ctr[i] = (ctr[i] + 1) & 0xff; if (ctr[i] !== 0) break; }
    }
    return out;
  }

  (typeof window !== 'undefined' ? window : globalThis).slAesCtr = aesCtr;
})();
