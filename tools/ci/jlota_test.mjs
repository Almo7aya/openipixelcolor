// Runs the web app's JieLi update (webui/js/jlota.js) against a simulated panel that follows the protocol
// (docs/OTHER-PANELS.md): the panel checks the page's authentication with E1, asks for the file in shuffled
// blocks, checks every byte and answers in 20-byte notifications.   usage: node tools/ci/jlota_test.mjs
import { e1 } from "../../webui/js/jl/e1.js";
import { jlUpdate, jlProbe, parseTargetInfo } from "../../webui/js/jlota.js";

const KEY = Uint8Array.of(0x06, 0x77, 0x5f, 0x87, 0x91, 0x8d, 0xd4, 0x23, 0x00, 0x5d, 0xf1, 0xd8, 0xcf, 0x0c, 0x14, 0x2b);
const ADDR = Uint8Array.of(0x11, 0x22, 0x33, 0x33, 0x22, 0x11);
const PASS = Uint8Array.of(2, 0x70, 0x61, 0x73, 0x73);
const eq = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
const fail = (msg) => { console.error("FAIL:", msg); process.exit(1); };

function makePanel(ufw, { checkOff = 0x40, checkLen = 0x30, block = 500, rounds = 1, e2 = 0, e6 = 0 } = {}) {
  const st = { auth: 0, r2: null, buf: new Uint8Array(0), sn: 0x40, got: new Set(), rounds, prepared: false, commands: [] };
  const listeners = new Set();
  const notify = (bytes) => {                               // in 20-byte notifications, like a small link
    for (let o = 0; o < bytes.length; o += 20) {
      const part = bytes.slice(o, o + 20);
      setTimeout(() => { for (const l of listeners) l({ target: { value: new DataView(part.buffer) } }); }, 0);
    }
  };
  const pkt = (flag, op, body) => {
    const p = new Uint8Array(body.length + 8);
    p.set([0xfe, 0xdc, 0xba, flag, op, body.length >> 8, body.length & 0xff]); p.set(body, 7); p[p.length - 1] = 0xef;
    return p;
  };
  const answer = (op, sn, params) => notify(pkt(0x00, op, Uint8Array.of(0, sn, ...params)));
  let order = [], waiting = null;
  const ask = () => {                                       // the panel's next request
    if (!order.length) { const s = st.sn++ & 0xff; waiting = { op: 0xe5, sn: s, done: true }; notify(pkt(0xc0, 0xe5, Uint8Array.of(s, 0, 0, 0, 0, 0, 0))); return; }
    const o = order.shift(), n = Math.min(block, ufw.length - o), s = st.sn++ & 0xff;
    waiting = { op: 0xe5, sn: s, o, n };
    notify(pkt(0xc0, 0xe5, Uint8Array.of(s, o >>> 24, (o >> 16) & 255, (o >> 8) & 255, o & 255, n >> 8, n & 255)));
  };
  const handle = (flag, op, body) => {
    if (!(flag & 0x80)) {                                   // the page's answer to our command
      if (!waiting || op !== waiting.op || body[1] !== waiting.sn || body[0] !== 0) fail(`unexpected answer ${op}`);
      if (op === 0xe5 && !waiting.done) {
        const data = body.subarray(2);
        if (!eq(data, ufw.subarray(waiting.o, waiting.o + waiting.n))) fail(`wrong data at ${waiting.o}`);
        st.got.add(waiting.o);
      }
      if (op === 0xe8) { ask(); return; }
      if (op === 0xe5 && waiting.done) { waiting = null; return; }
      ask();
      return;
    }
    st.commands.push(op);
    const sn = body[0], p = body.subarray(1);
    if (op === 0x03) answer(op, sn, [2, 0x00, 0x20, 2, 0x05, 0x00, 3, 0x08, 1, 0, 2, 0x09, 0]);
    else if (op === 0xe1) answer(op, sn, [0, 0, checkOff >> 8, checkOff & 255, 0, checkLen]);
    else if (op === 0xe2) {
      if (!st.prepared) fail("no prepare command before 0xE2");
      if (!eq(p, ufw.subarray(checkOff, checkOff + checkLen))) fail("0xE2 sent the wrong bytes");
      answer(op, sn, [e2]);
    } else if (op === 0xe3) {
      answer(op, sn, [0]);
      order = []; for (let o = 0; o < ufw.length; o += block) order.push(o);
      order.sort(() => Math.random() - 0.5);
      setTimeout(() => { const s = st.sn++ & 0xff; waiting = { op: 0xe8, sn: s }; notify(pkt(0xc0, 0xe8, Uint8Array.of(s, 0, (ufw.length >> 16) & 255, (ufw.length >> 8) & 255, ufw.length & 255))); }, 5);
    } else if (op === 0xe6) {
      if (st.got.size !== Math.ceil(ufw.length / block)) fail(`panel got ${st.got.size} blocks`);
      answer(op, sn, [--st.rounds > 0 ? 0x80 : e6]);
      st.got = new Set();
    } else if (op === 0xe7) { st.rebooted = true; answer(op, sn, []); }
    else fail(`unknown command ${op}`);
  };
  const receive = (bytes) => {
    if (st.auth === 0) {
      if (bytes.length === 17 && bytes[0] === 0) { notify(Uint8Array.of(1, ...e1(KEY, bytes.subarray(1), ADDR))); st.auth = 1; return; }
      fail("expected the page's challenge");
    }
    if (st.auth === 1) {
      if (!eq(bytes, PASS)) fail("expected pass");
      st.r2 = crypto.getRandomValues(new Uint8Array(16));
      notify(Uint8Array.of(0, ...st.r2)); st.auth = 2; return;
    }
    if (st.auth === 2) {
      if (!eq(bytes, Uint8Array.of(1, ...e1(KEY, st.r2, ADDR)))) fail("the page's answer to the panel's challenge is wrong");
      notify(PASS); st.auth = 3; return;
    }
    const b = new Uint8Array(st.buf.length + bytes.length); b.set(st.buf); b.set(bytes, st.buf.length);
    let o = 0;
    while (b.length - o >= 8) {
      if (b[o] !== 0xfe || b[o + 1] !== 0xdc || b[o + 2] !== 0xba) fail("bad packet start");
      const len = (b[o + 5] << 8) | b[o + 6];
      if (b.length - o < len + 8) break;
      if (b[o + len + 7] !== 0xef) fail("bad packet end");
      handle(b[o + 3], b[o + 4], b.slice(o + 7, o + 7 + len));
      o += len + 8;
    }
    st.buf = b.slice(o);
  };
  const wr = { properties: { writeWithoutResponse: true, write: true },
    writeValueWithoutResponse: async (part) => { if (part.length > 244) fail("write too long"); st.quick = true; receive(Uint8Array.from(part)); },
    writeValueWithResponse: async (part) => { if (part.length > 244) fail("write too long"); st.confirmed = true; receive(Uint8Array.from(part)); } };
  const nt = { addEventListener: (_, l) => listeners.add(l), removeEventListener: (_, l) => listeners.delete(l),
    startNotifications: async () => nt, stopNotifications: async () => nt };
  const server = { getPrimaryService: async (u) => { if (u !== 0xae00) fail("service"); return { getCharacteristic: async (c) => (c === 0xae01 ? wr : nt) }; } };
  return { server, st, prepare: async () => { st.prepared = true; } };
}

async function run(name, opts, expectError, { careful = false, result } = {}) {
  const ufw = new Uint8Array(123457);
  for (let o = 0; o < ufw.length; o += 65536) crypto.getRandomValues(ufw.subarray(o, o + 65536));
  const panel = makePanel(ufw, opts);
  let last = 0;
  try {
    await jlUpdate({ server: panel.server, ufw, careful, prepare: panel.prepare, progress: (d, t) => { last = d / t; } });
    if (expectError) fail(`${name}: should have failed`);
    if (!panel.st.rebooted || last < 1) fail(`${name}: not finished (${last})`);
  } catch (e) {
    if (!expectError || !String(e.message).includes(expectError)) fail(`${name}: ${e.message}`);
    if (result !== undefined && e.result !== result) fail(`${name}: result ${e.result}, not ${result}`);
  }
  if (careful && (panel.st.quick || !panel.st.confirmed)) fail(`${name}: not every write was confirmed`);
  console.log(`ok  ${name}`);
}

const info = parseTargetInfo(Uint8Array.of(
  2, 0x00, 0x20, 2, 0x05, 0x00, 2, 0x06, 0x01,
  3, 0x08, 0x01, 0x00, 2, 0x09, 0x00,
  5, 0x0d, 0x00, 0x80, 0x02, 0x1c,
));
if (info.protocolVersion !== 0x20 || info.deviceVersion !== 0 || info.firmwareVersion !== null ||
    info.sdkType !== 1 || info.maxMtu?.tx !== 128 || info.maxMtu?.rx !== 540 ||
    !info.dualBank || info.needLoader || info.mandatory) fail("target info attribute decoding");
const probePanel = makePanel(new Uint8Array(0));
const probe = await jlProbe({ server: probePanel.server });
if (!probe.dualBank || probe.needLoader || probe.protocolVersion !== 0x20 ||
    probe.deviceVersion !== 0 || probe.firmwareVersion !== null ||
    !eq(probePanel.st.commands, [0x03]) || probePanel.st.prepared || probePanel.st.rebooted)
  fail("probe must only read target info");
console.log("ok  read-only probe");
await run("update", {});
await run("update in two rounds", { rounds: 2 });
await run("panel refuses the file", { e2: 2 }, "doesn't fit");
await run("panel reports a key mismatch", { e6: 3 }, "key", { result: 3 });
await run("panel finds an error in the data", { e6: 1 }, "error in the data", { result: 1 });
await run("careful: every write confirmed", {}, undefined, { careful: true });
console.log("jlota: all passed");
