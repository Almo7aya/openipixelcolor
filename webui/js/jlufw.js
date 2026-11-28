// Reads a JieLi update file (.ufw) the way the panel will: which chip and product it is for, and the program
// inside, decrypted with the board's key (firmware-jieli/tools/ufw_pack.py describes the format). The page
// uses it to tell which panel a file is for and which openipixelcolor version it holds, before installing.

function step(k) { return ((k << 1) ^ (k & 0x8000 ? 0x1021 : 0)) & 0xffff; }
function enc(data, key) {
  const out = new Uint8Array(data.length);
  for (let i = 0; i < data.length; i++) { out[i] = data[i] ^ (key & 0xff); key = step(key); }
  return out;
}
function crc16(data) {
  let c = 0;
  for (const b of data) {
    c ^= b << 8;
    for (let i = 0; i < 8; i++) c = c & 0x8000 ? ((c << 1) ^ 0x1021) & 0xffff : (c << 1) & 0xffff;
  }
  return c;
}
/* the SFC scrambling: 32-byte blocks from `base`, each with key ^ ((block - base) >> 2) */
function sfc(data, addr, base, key) {
  const out = new Uint8Array(data.length);
  for (let i = 0; i < data.length;) {
    const a = addr + i, blk = base + ((a - base) & ~31), skip = a - blk;
    let k = (key ^ ((blk - base) >> 2)) & 0xffff;
    for (let s = 0; s < skip; s++) k = step(k);
    const n = Math.min(32 - skip, data.length - i);
    for (let j = 0; j < n; j++) { out[i + j] = data[i + j] ^ (k & 0xff); k = step(k); }
    i += n;
  }
  return out;
}
const le32 = (p, o) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
const le16 = (p, o) => p[o] | (p[o + 1] << 8);
const text = (p) => new TextDecoder("latin1").decode(p).split("\0")[0];

/** a .ufw at all? (its header checks out) -> { chip, entries } or null */
export function ufwHeader(bytes) {
  if (bytes.length < 0x400) return null;
  const h = enc(bytes.subarray(0, 0x40), 0xffff);
  if (crc16(h.subarray(2)) !== le16(h, 0) || le32(h, 4) !== bytes.length) return null;
  const entries = [];
  for (let i = 0; i < le16(h, 8); i++) {
    const e = enc(bytes.subarray(0x40 + i * 0x50, 0x40 + (i + 1) * 0x50), 0xffff);
    entries.push({ type: le16(e, 0), off: le32(e, 8), size: le32(e, 12), name: text(e.subarray(0x40)) });
  }
  return { chip: text(h.subarray(16)), entries };
}

/**
 * What a .ufw holds: { chip, pid, app, tag, area } (app, tag and area null when the key doesn't open it), or
 * null when it isn't a .ufw. tag: { version, family, w, h } from openipixelcolor's text in the program; area:
 * the length of the first flash image's program area (about what a panel that pulls the file reads).
 */
export function readUfw(bytes, key) {
  const head = ufwHeader(bytes);
  if (!head) return null;
  const f = head.entries.find((e) => e.type === 0);
  if (!f || f.off + f.size > bytes.length) return null;
  const fl = bytes.subarray(f.off, f.off + f.size);
  let pid = "";
  for (let i = 16; i < 32 && fl[i] !== 0xff && fl[i] !== 0; i++) pid += String.fromCharCode(fl[i]);
  const out = { chip: head.chip, pid, app: null, tag: null, area: null };
  if (key == null) return out;
  let bank = 0;
  for (let k = 0; k < 5; k++) {
    const e = enc(fl.subarray(0x20 + 32 * k, 0x40 + 32 * k), 0xffff);
    if (e[12] === 0x81) { bank = le32(e, 4); break; }
  }
  if (!bank || bank + 0x120 > fl.length) return out;
  const info = enc(fl.subarray(bank - 0x20, bank), 0xffff), len = le32(info, 8);
  if (bank + len > fl.length) return out;
  const area = sfc(fl.subarray(bank, bank + len), bank, bank, key);
  if (crc16(area) !== le16(info, 2)) return out;                // not this board's key
  out.area = len;
  for (let o = 0x20; o < 0x120; o += 32) {
    const e = area.subarray(o, o + 32);
    if (e[12] === 0x82 && text(e.subarray(16)) === "app.bin") {
      out.app = area.subarray(le32(e, 4), le32(e, 4) + le32(e, 8));
      break;
    }
  }
  if (out.app) {
    const m = new TextDecoder("latin1").decode(out.app).match(/openipixelcolor (\d+) board f(\d+) (\d+)x(\d+)/);
    if (m) out.tag = { version: m[1], family: Number(m[2]), w: Number(m[3]), h: Number(m[4]) };
  }
  return out;
}
