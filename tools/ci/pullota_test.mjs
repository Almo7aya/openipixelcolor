// Runs the web app's update for panels that pull their update file (webui/js/pullota.js, the 192 x 32) against
// a simulated panel that follows the protocol (docs/OTHER-PANELS.md): it echoes the start command, asks for
// pieces in shuffled order and sizes (some notifications twice, one piece asked again), checks every byte it
// gets and reports a status.   usage: node tools/ci/pullota_test.mjs
import { pullUpdate } from "../../webui/js/pullota.js";

const fail = (msg) => { console.error("FAIL:", msg); process.exit(1); };
const eq = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
const START = [0x05, 0x00, 0xaa, 0x55, 0x02];
const u32 = (v) => [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255];

/* opts: status (the last byte it reports), stopAfter (requests before it goes silent), silent (never starts),
   beyond (asks past the end of the file) */
function makePanel(file, { status = 1, stopAfter = Infinity, silent = false, beyond = false } = {}) {
  const st = { started: false, answered: 0, writes: 0, inFlight: 0, maxWrite: 0, asks: [] };
  const listeners = new Set();
  const notify = (bytes, twice = false) => {
    for (let k = 0; k < (twice ? 2 : 1); k++) setTimeout(() => { for (const l of listeners) l(Uint8Array.from(bytes)); }, 1);
  };
  /* what it will ask for: pieces of 1-512 bytes over the first part of the file, shuffled, then one again */
  const plan = [];
  for (let o = 0, n; o < 40000; o += n) { n = 1 + Math.floor(Math.random() * 512); plan.push([o, Math.min(n, file.length - o)]); }
  plan.sort(() => Math.random() - 0.5);
  plan.push(plan[3]);
  if (beyond) plan.splice(5, 0, [file.length - 10, 100]);
  let want = null, buf = [];
  const ask = () => {
    if (st.answered >= stopAfter) return;                  /* gone quiet */
    if (!plan.length) { notify([0x05, 0x00, 0xaa, 0x55, status]); return; }
    const [o, n] = plan.shift();
    want = { o, n, req: [0x0c, 0x00, 0xa5, 0x5a, ...u32(o), ...u32(n)] };
    st.asks.push(o);
    notify(want.req, Math.random() < 0.3);
  };
  const write = async (bytes) => {
    if (st.inFlight) fail("a write started before the last one finished");
    st.inFlight++; st.writes++; st.maxWrite = Math.max(st.maxWrite, bytes.length);
    await new Promise((r) => setTimeout(r, 0));
    st.inFlight--;
    if (!st.started) {
      if (!eq([...bytes], START)) fail("the first write isn't the start command");
      st.started = true;
      if (silent) return;
      notify(START, true);                                 /* the echo, here twice */
      setTimeout(ask, 5);
      return;
    }
    if (!want) fail("data before a request");
    buf.push(...bytes);
    if (buf.length < 2) return;
    const len = buf[0] | (buf[1] << 8);
    if (buf.length < len) return;
    if (buf.length > len) fail("more bytes than the frame's length");
    if (len !== want.n + 12 || buf[2] !== 0xa5 || buf[3] !== 0x5a || !eq(buf.slice(4, 12), want.req.slice(4)))
      fail(`wrong frame header for ${want.o}`);
    if (!eq(buf.slice(12), [...file.subarray(want.o, want.o + want.n)])) fail(`wrong data at ${want.o}`);
    buf = []; want = null; st.answered++;
    setTimeout(ask, 1);
  };
  const listen = (fn) => { listeners.add(fn); return () => listeners.delete(fn); };
  return { st, write, listen };
}

async function run(name, opts, expectError, piece = 244) {
  const file = new Uint8Array(100000).map(() => Math.floor(Math.random() * 256));
  const p = makePanel(file, opts);
  let last = 0;
  try {
    await pullUpdate({ file, write: p.write, listen: p.listen, expect: 40000, piece, gap: 0, quietMs: 300,
      progress: (d, t) => { if (d > t) fail("progress past the total"); last = d; } });
    if (expectError) fail(`${name}: should have failed`);
    if (p.st.maxWrite > piece) fail(`${name}: a write of ${p.st.maxWrite} bytes`);
    if (last < 40000) fail(`${name}: progress ${last}`);
    if (p.st.answered !== p.st.asks.length) fail(`${name}: ${p.st.answered} of ${p.st.asks.length} requests answered`);
  } catch (e) {
    if (!expectError || !String(e.message).includes(expectError)) fail(`${name}: ${e.message}`);
  }
  console.log(`ok  ${name}`);
}

await run("update", {});
await run("update in writes of 509 bytes", {}, null, 509);
await run("the panel reports a failure", { status: 0x83 }, "status 131");
await run("the panel stops asking", { stopAfter: 20 }, "stopped asking");
await run("the panel never starts", { silent: true }, "didn't start");
await run("the panel asks past the end of the file", { beyond: true }, "doesn't have");
console.log("pullota: all passed");
