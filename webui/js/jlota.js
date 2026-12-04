// JieLi's Bluetooth update (RCSP), for panels on JieLi chips (the 48 x 24, firmware family 23). Written from
// how the protocol behaves (docs/OTHER-PANELS.md); the same path updates the stock firmware and openipixelcolor.
//
//  Service 0xAE00: the page writes to AE01, the panel notifies on AE02.
//  1. Authentication, plain messages: page 00+R1, panel 01+E1(R1), page 02 "pass", panel 00+R2, page 01+E1(R2),
//     panel 02 "pass". E1 is Bluetooth's E1 function with JieLi's fixed link key (jl/e1.js).
//  2. Packets: FE DC BA | flag | opcode | length (2, big-endian, of the body) | body | EF. Flag 0xC0 = command that
//     wants an answer, 0x00 = answer. A command's body starts with a sequence number, an answer's with a status
//     byte and the sequence number of the command.
//  3. Update (two banks): target info (0x03), the bytes of the file the panel asks to check (0xE1, 0xE2),
//     enter update mode (0xE3), then the panel asks for the file piece by piece (0xE8 total, 0xE5 offset+length,
//     0xE5 0/0 = done), result (0xE6: 0 done, 0x80 one more round from 0xE3), restart (0xE7).
import { e1 } from "./jl/e1.js";
import { ufwHeader } from "./jlufw.js";

export const JL_SVC = 0xae00;
const WR = 0xae01, NT = 0xae02;
const LINK_KEY = Uint8Array.of(0x06, 0x77, 0x5f, 0x87, 0x91, 0x8d, 0xd4, 0x23, 0x00, 0x5d, 0xf1, 0xd8, 0xcf, 0x0c, 0x14, 0x2b);
const AUTH_ADDR = Uint8Array.of(0x11, 0x22, 0x33, 0x33, 0x22, 0x11);
const PASS = Uint8Array.of(0x02, 0x70, 0x61, 0x73, 0x73);
const CMD_MS = 3000, CMD_TRIES = 4, DEVICE_MS = 20000;

const E2_TEXT = { 1: "the panel's battery is too low", 2: "the panel says the file doesn't fit it",
  3: "the panel already has this version", 6: "the panel is already updating", 7: "the panel has another connection" };
const E6_TEXT = { 1: "the panel found an error in the data it received", 2: "the update failed on the panel",
  3: "the file's key doesn't match the panel", 4: "the panel says the file is damaged", 5: "the file is for another kind of panel",
  6: "a length was wrong", 7: "the panel couldn't read its flash", 8: "the panel timed out", 9: "the panel already has this file" };

export class JlUpdateError extends Error {
  constructor(message, result = null) { super(message); this.result = result; }   /* result: 0xE6's code */
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const eq = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
const u32 = (p, o) => ((p[o] << 24) | (p[o + 1] << 16) | (p[o + 2] << 8) | p[o + 3]) >>> 0;
const u16 = (p, o) => (p[o] << 8) | p[o + 1];

/** the target info list: version, two banks, update pending */
export function parseTargetInfo(p) {
  const info = {
    protocolVersion: null, deviceVersion: null, bootloaderVersion: null,
    firmwareVersion: null, dualBank: null, needLoader: null, mandatory: null,
    sdkType: null, maxMtu: null, md5GameSupport: null,
  };
  for (let i = 0; i + 1 < p.length;) {
    const L = p[i];
    if (L < 2 || i + 1 + L > p.length) break;
    const T = p[i + 1], V = p.subarray(i + 2, i + 1 + L);
    if (T === 0x00 && V.length >= 1) info.protocolVersion = V[0];
    if (T === 0x05 && V.length >= 1) info.deviceVersion = V[0];
    if (T === 0x07 && V.length >= 2) info.bootloaderVersion = u16(V, 0);
    if (T === 0x06 && V.length >= 1) info.sdkType = V[0];
    if (T === 0x08 && V.length >= 2) {
      info.dualBank = V[0] === 1;
      info.needLoader = V[1] === 1;
    }
    if (T === 0x09 && V.length >= 1) info.mandatory = V[0] === 1;
    if (T === 0x0d && V.length >= 4) info.maxMtu = { tx: u16(V, 0), rx: u16(V, 2) };
    if (T === 0x13 && V.length >= 1) info.md5GameSupport = V[0] === 1;
    i += 1 + L;
  }
  return info;
}

function packet(flag, op, body) {
  const p = new Uint8Array(body.length + 8);
  p.set([0xfe, 0xdc, 0xba, flag, op, body.length >> 8, body.length & 0xff]);
  p.set(body, 7);
  p[p.length - 1] = 0xef;
  return p;
}

class Rcsp {
  constructor(wr, nt, log) {
    this.wr = wr; this.nt = nt; this.log = log;
    this.slice = 244;
    this.withResponse = !wr.properties.writeWithoutResponse;
    this.authed = false;
    this.raw = [];                // plain messages (authentication)
    this.buf = new Uint8Array(0); // packets being put together
    this.waiters = [];            // { test, resolve, reject, timer }
    this.onCommand = null;        // the panel's own commands (0xE5 ...)
    this.sn = 1 + Math.floor(Math.random() * 255);
    this.queue = Promise.resolve();
    this.listener = (e) => this.receive(new Uint8Array(e.target.value.buffer.slice(0)));
    nt.addEventListener("characteristicvaluechanged", this.listener);
  }

  close() {
    this.nt.removeEventListener("characteristicvaluechanged", this.listener);
    for (const w of this.waiters) { clearTimeout(w.timer); w.reject(new JlUpdateError("The connection closed.")); }
    this.waiters = [];
  }

  // writes in order, cut to what the link takes; one packet's pieces never mix with another's
  send(bytes) {
    const job = this.queue.then(async () => {
      for (let o = 0; o < bytes.length;) {
        const part = bytes.subarray(o, o + this.slice);
        try {
          if (this.withResponse) await this.wr.writeValueWithResponse(part);
          else await this.wr.writeValueWithoutResponse(part);
          o += part.length;
        } catch (e) {
          if (this.slice > 20) { this.slice = 20; continue; }       // the link takes less: retry small
          throw e;
        }
      }
    });
    this.queue = job.catch(() => {});
    return job;
  }

  receive(data) {
    if (!this.authed) { this.raw.push(data); this.wake(); return; }
    let b = new Uint8Array(this.buf.length + data.length);
    b.set(this.buf); b.set(data, this.buf.length);
    for (;;) {
      let s = 0;
      while (s + 2 < b.length && !(b[s] === 0xfe && b[s + 1] === 0xdc && b[s + 2] === 0xba)) s++;
      b = b.subarray(s);
      if (b.length < 8) break;
      const len = u16(b, 5);
      if (b.length < len + 8) break;
      if (b[len + 7] !== 0xef) { b = b.subarray(1); continue; }           // not a packet: look further
      this.packet(b[3], b[4], b.slice(7, 7 + len));
      b = b.subarray(len + 8);
    }
    this.buf = b.slice();
  }

  packet(flag, op, body) {
    if (flag & 0x80) {                                  // the panel's command: body = sn + params
      if (this.onCommand) this.onCommand(op, body[0], body.subarray(1));
      return;
    }
    this.raw.push({ op, status: body[0], sn: body[1], params: body.subarray(2) });
    this.wake();
  }

  wake() {
    for (const w of [...this.waiters]) {
      const i = this.raw.findIndex(w.test);
      if (i >= 0) {
        const m = this.raw.splice(i, 1)[0];
        clearTimeout(w.timer);
        const j = this.waiters.indexOf(w);
        if (j >= 0) this.waiters.splice(j, 1);
        w.resolve(m);
      }
    }
  }

  wait(test, ms) {
    return new Promise((resolve, reject) => {
      const w = { test, resolve, reject, timer: 0 };
      w.timer = setTimeout(() => {
        const i = this.waiters.indexOf(w);
        if (i >= 0) this.waiters.splice(i, 1);
        reject(new JlUpdateError("timeout"));
      }, ms);
      this.waiters.push(w);
      this.wake();
    });
  }

  async auth() {
    const r1 = crypto.getRandomValues(new Uint8Array(16));
    const want = Uint8Array.of(1, ...e1(LINK_KEY, r1, AUTH_ADDR));
    let answer = null;
    for (let i = 0; i < 3 && !answer; i++) {
      await this.send(Uint8Array.of(0, ...r1));
      answer = await this.wait((m) => m instanceof Uint8Array && m.length === 17 && m[0] === 1, CMD_MS).catch(() => null);
    }
    if (!answer) throw new JlUpdateError("The panel didn't answer the update service.");
    if (!eq(answer, want)) throw new JlUpdateError("The panel's update service didn't accept the link key.");
    await this.send(PASS);
    const r2 = await this.wait((m) => m instanceof Uint8Array && m.length === 17 && m[0] === 0, CMD_MS)
      .catch(() => { throw new JlUpdateError("The panel stopped during the update service's check."); });
    await this.send(Uint8Array.of(1, ...e1(LINK_KEY, r2.subarray(1), AUTH_ADDR)));
    await this.wait((m) => m instanceof Uint8Array && eq(m, PASS), CMD_MS)
      .catch(() => { throw new JlUpdateError("The panel's update service didn't accept this page."); });
    this.authed = true;
    this.raw = [];
    this.log?.("Update service: checked");
  }

  async cmd(op, params = [], { tries = CMD_TRIES, ms = CMD_MS } = {}) {
    const sn = this.sn;
    this.sn = (this.sn + 1) & 0xff;
    const p = packet(0xc0, op, Uint8Array.of(sn, ...params));
    for (let i = 0; i < tries; i++) {
      await this.send(p);
      const m = await this.wait((m) => !(m instanceof Uint8Array) && m.op === op && m.sn === sn, ms).catch(() => null);
      if (m) {
        if (m.status !== 0) throw new JlUpdateError(`The panel refused command ${op.toString(16)} (status ${m.status}).`);
        return m.params;
      }
    }
    throw new JlUpdateError(`The panel didn't answer command ${op.toString(16)}.`);
  }

  reply(op, sn, data = [], status = 0) {
    const body = new Uint8Array(2 + data.length);
    body[0] = status; body[1] = sn; body.set(data, 2);
    return this.send(packet(0x00, op, body));
  }
}

/** Authenticate and read target info only. No E1-E8 OTA commands or prepare/reset. */
export async function jlProbe({ server, log }) {
  const svc = await server.getPrimaryService(JL_SVC);
  const wr = await svc.getCharacteristic(WR), nt = await svc.getCharacteristic(NT);
  await nt.startNotifications();
  const r = new Rcsp(wr, nt, log);
  try {
    await r.auth();
    const raw = await r.cmd(0x03, [0xff, 0xff, 0xff, 0xff, 0x00]);
    const info = parseTargetInfo(raw);
    // A missing or truncated TLV is unknown, not a report of single-bank mode.
    let bankReported = false;
    for (let i = 0; i + 1 < raw.length;) {
      const len = raw[i];
      if (!len || i + 1 + len > raw.length) break;
      if (raw[i + 1] === 0x08 && len >= 3) bankReported = true;
      i += 1 + len;
    }
    return { ...info, dualBank: bankReported ? info.dualBank : null,
      needLoader: bankReported ? info.needLoader : null, raw: Array.from(raw) };
  } finally {
    r.close();
    await nt.stopNotifications().catch(() => {});
  }
}

/**
 * Update a panel through JieLi's update service.
 *   server    the connected GATT server
 *   ufw       the update file (Uint8Array)
 *   prepare   async () => {}: sent before the update starts (the panel's own "get ready" command)
 *   progress  (done, total) => {}
 *   log       (text) => {}
 *   careful   each write waits for the panel's Bluetooth to confirm it (slower; for a panel that found an
 *             error in what it received)
 * Resolves when the panel has the file and restarts; throws JlUpdateError with a sentence for people.
 */
export async function jlUpdate({ server, ufw, prepare, progress, log, careful = false }) {
  const svc = await server.getPrimaryService(JL_SVC);
  const wr = await svc.getCharacteristic(WR), nt = await svc.getCharacteristic(NT);
  await nt.startNotifications();
  const r = new Rcsp(wr, nt, log);
  if (careful && wr.properties.write) r.withResponse = true;
  // which parts of the file the panel reads (a .ufw holds one flash image per kind of flash chip): logged at
  // the end, so a report says which image a panel took
  const parts = ufwHeader(ufw)?.entries ?? [];
  const partOf = (o) => parts.find((e) => o >= e.off && o < e.off + e.size)?.name ?? `0x${o.toString(16)}`;
  const reads = new Map();
  let biggest = 0;
  const noteRead = (o, n) => { const k = partOf(o); reads.set(k, (reads.get(k) || 0) + n); biggest = Math.max(biggest, n); };
  try {
    await r.auth();
    const info = parseTargetInfo(await r.cmd(0x03, [0xff, 0xff, 0xff, 0xff, 0x00]));
    log?.(`Update service: version ${info.version ?? "?"}, ${info.dualBank ? "two banks" : "one bank"}`);
    if (!info.dualBank) throw new JlUpdateError("This panel updates in a way the page doesn't support yet.");

    if (prepare) { await prepare(); await sleep(200); }

    const e1r = await r.cmd(0xe1);
    const off = e1r.length >= 6 ? u32(e1r, 0) : 0, len = e1r.length >= 6 ? u16(e1r, 4) : 0;
    if (off + len > ufw.length) throw new JlUpdateError("The panel asked to check more than the file holds.");
    if (len) log?.(`Update service: the panel checks ${len} bytes of ${partOf(off)} (at ${off})`);
    const e2r = await r.cmd(0xe2, off || len ? ufw.subarray(off, off + len) : [0]);
    if (e2r[0] !== 0) throw new JlUpdateError(`The panel won't take this file: ${E2_TEXT[e2r[0]] || `reason ${e2r[0]}`}.`);

    let total = ufw.length, base = 0, sent = 0;
    for (let round = 0; round < 4; round++) {
      const e3r = await r.cmd(0xe3);
      if (e3r[0] !== 0) throw new JlUpdateError("The panel didn't start updating.");
      await new Promise((resolve, reject) => {
        let timer = 0;
        const arm = () => { clearTimeout(timer); timer = setTimeout(() => reject(new JlUpdateError("The panel stopped asking for the file.")), DEVICE_MS); };
        arm();
        r.onCommand = (op, sn, p) => {
          if (op === 0xe8) {                            // total size (and how much it has)
            total = p.length >= 4 ? u32(p, 0) || total : total;
            base = p.length >= 8 ? u32(p, 4) : 0;
            log?.(`Update service: ${total} bytes to send${base ? `, from ${base}` : ""}`);
            sent = 0;
            r.reply(op, sn).catch(reject);
            progress?.(base, total);
            arm();
          } else if (op === 0xe5) {                     // a piece of the file, or 0/0: done
            const o = p.length >= 6 ? u32(p, 0) : 0, n = p.length >= 6 ? u16(p, 4) : 0;
            if (!o && !n) { clearTimeout(timer); r.reply(op, sn).then(resolve, reject); return; }
            if (o + n > ufw.length) { clearTimeout(timer); reject(new JlUpdateError("The panel asked for more than the file holds.")); return; }
            r.reply(op, sn, ufw.subarray(o, o + n)).catch(reject);
            noteRead(o, n);
            sent += n;
            progress?.(Math.min(base + sent, total), total);
            arm();
          } else if (op === 0xe4) {                     // the panel left update mode
            clearTimeout(timer);
            r.reply(op, sn).catch(() => {});
            reject(new JlUpdateError("The panel stopped the update."));
          } else if (op === 0xd1) {
            r.reply(op, sn, p.subarray(0, 2)).catch(() => {});
          } else {
            r.reply(op, sn, [], 1).catch(() => {});
          }
        };
      });
      r.onCommand = null;
      const e6r = await r.cmd(0xe6);
      if (e6r[0] === 0) {
        progress?.(total, total);
        await r.cmd(0xe7, [0], { tries: 1 }).catch(() => {});   // restart; the panel may go before it answers
        log?.("Update service: done, the panel restarts");
        return;
      }
      if (e6r[0] !== 0x80) throw new JlUpdateError(`The update failed: ${E6_TEXT[e6r[0]] || `reason ${e6r[0]}`}.`, e6r[0]);
      log?.("Update service: one more round");
    }
    throw new JlUpdateError("The update didn't finish.");
  } finally {
    if (reads.size) log?.(`Update service: the panel read ${[...reads].map(([k, n]) => `${k} (${n} bytes)`).join(", ")}, in pieces of up to ${biggest} bytes${r.withResponse ? ", each write confirmed" : ""}`);
    r.close();
    nt.stopNotifications().catch(() => {});
  }
}
