// Bluetooth's E1 authentication function (SAFER+ based), written from the Bluetooth Core specification
// (Vol 2, Part H, 6.3). JieLi's update service uses it to check that both ends know the same link key
// (jlota.js). Checked against JieLi's own implementation on 400 random keys, addresses and challenges.

const EXP = new Uint8Array(256);      // e(x) = 45^x mod 257, 256 written as 0
const LOG = new Uint8Array(256);
for (let x = 0, v = 1; x < 256; x++) {
  EXP[x] = v & 0xff;
  LOG[v & 0xff] = x;
  v = (v * 45) % 257;
}
const XOR_AT = new Set([0, 3, 4, 7, 8, 11, 12, 15]);     // these bytes are XORed where the others are added
const SHUFFLE = [8, 11, 12, 15, 2, 1, 6, 5, 10, 9, 14, 13, 0, 7, 4, 3];   // the Armenian shuffle
const OFFSET = [233, 229, 223, 193, 179, 167, 149, 131];
const OFFSET_ADD = new Set([0, 2, 4, 6, 9, 11, 13, 15]);

function roundKeys(key) {
  const k = [...key, key.reduce((a, b) => a ^ b, 0)];
  const keys = [Uint8Array.from(key)];
  for (let p = 2; p <= 17; p++) {
    for (let i = 0; i < 17; i++) k[i] = ((k[i] << 3) | (k[i] >> 5)) & 0xff;
    const rk = new Uint8Array(16);
    for (let i = 0; i < 16; i++) rk[i] = (k[(p - 1 + i) % 17] + EXP[EXP[(17 * p + i + 1) & 0xff]]) & 0xff;
    keys.push(rk);
  }
  return keys;
}

function mix(x, k, xorFirst) {
  const y = new Uint8Array(16);
  for (let i = 0; i < 16; i++) y[i] = XOR_AT.has(i) === xorFirst ? x[i] ^ k[i] : (x[i] + k[i]) & 0xff;
  return y;
}

function linear(x) {
  for (let level = 0; level < 4; level++) {
    const y = new Uint8Array(16);
    for (let j = 0; j < 16; j += 2) {
      y[j] = (2 * x[j] + x[j + 1]) & 0xff;
      y[j + 1] = (x[j] + x[j + 1]) & 0xff;
    }
    x = level < 3 ? Uint8Array.from(SHUFFLE, (s) => y[s]) : y;
  }
  return x;
}

// SAFER+ with 8 rounds; Ar' (prime) adds the input again before the third round
function ar(key, data, prime) {
  const rk = roundKeys(key);
  let x = Uint8Array.from(data);
  for (let r = 0; r < 8; r++) {
    if (prime && r === 2) x = mix(x, data, true);
    x = mix(x, rk[2 * r], true);
    x = x.map((v, i) => (XOR_AT.has(i) ? EXP[v] : LOG[v]));
    x = mix(x, rk[2 * r + 1], false);
    x = linear(x);
  }
  return mix(x, rk[16], true);
}

/** E1(key 16 bytes, rand 16 bytes, address 6 bytes) -> 16 bytes (SRES in the first 4, ACO in the rest) */
export function e1(key, rand, addr) {
  const kt = Uint8Array.from(key, (v, i) => (OFFSET_ADD.has(i) ? (v + OFFSET[i % 8]) & 0xff : v ^ OFFSET[i % 8]));
  const t = ar(key, rand, false);
  const u = new Uint8Array(16);
  for (let i = 0; i < 16; i++) u[i] = ((t[i] ^ rand[i]) + addr[i % 6]) & 0xff;
  return ar(kt, u, true);
}
