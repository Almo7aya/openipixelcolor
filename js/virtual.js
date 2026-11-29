// What the panel shows, in the panel preview. panel.wasm is the firmware's own display code
// (firmware/src/app, built by tools/wasm/build.py): it gets every packet this page sends to the panel, and
// each status poll (every 4 s) puts it back in step if the panel changed by itself (its button, shuffle,
// another phone). Effects, clocks, text, pictures and animations sent from this browser come out the same
// as on the panel; random effects (stars, fireworks) differ in the details.
// The panel code is built once per drawing size (panel.wasm for 32 x 32, panel-<w>x<h>.wasm for the JieLi
// panels, which draw at their own size); the page loads the one for the connected panel.
import { on, store } from "./core.js?v=482e553";
import { CMD, MODE, packet, u32, rd32 } from "./protocol.js?v=482e553";
import { panel, onPacket } from "./ble.js?v=482e553";
import { pix, drawMirror, claimMirror, mirrorOwner, mirrorNote, mirrorTag } from "./mirror.js?v=482e553";
import { getAnim } from "./idb.js?v=482e553";
import { size, npx, sizeText } from "./size.js?v=482e553";
import OPA from "./create/anim-codec.js?v=482e553";

/* the drawing sizes tools/wasm/build.py builds the panel code for */
const WASM = { "32x32": "panel.wasm", "32x16": "panel-32x16.wasm", "96x16": "panel-96x16.wasm",
               "48x24": "panel-48x24.wasm", "64x32": "panel-64x32.wasm", "192x32": "panel-192x32.wasm" };
const sizeKey = () => `${size.w}x${size.h}`;
export const previewable = () => sizeKey() in WASM;

let vp = null, vpKey = "", synced = false, nowCaption = "", missing = null;
const now = () => Math.floor(performance.now()) >>> 0;
const mem = () => new Uint8Array(vp.memory.buffer);
const modules = new Map();                               // size -> compiled module
async function moduleFor(key) {
  if (!modules.has(key)) modules.set(key, fetch(WASM[key]).then((r) => r.arrayBuffer()).then((b) => WebAssembly.compile(b)));
  return modules.get(key);
}
/* the panel code for the current size, started as after switching on (nothing for a size without a build) */
async function loadVp() {
  const key = sizeKey();
  if (key === vpKey) return;
  vpKey = key; vp = null; synced = false; welcome = false;
  if (!(key in WASM)) return;
  try {
    const inst = await WebAssembly.instantiate(await moduleFor(key), {});
    if (vpKey !== key) return;                         // the size changed again meanwhile
    vp = inst.exports;
    vp.vp_init(now());
  } catch (e) { vp = null; }                             // no preview of the panel; everything else works
}

/* ---- talking to the virtual panel ---- */
function feed(bytes) {
  if (!vp || bytes.length > 8192) return null;
  const c = bytes[2] | (bytes[3] << 8);
  if (c === CMD.OTA_BEGIN || c === CMD.OTA_CHUNK) return null;
  mem().set(bytes, vp.vp_in());
  const r = vp.vp_cmd(bytes.length, now());
  const at = vp.vp_reply();
  return { r, reply: mem().slice(at, at + 16) };
}
const cmd = (c, payload = []) => feed(packet(c, payload));

/* what the page sent last, to show it again after the page is reopened */
let lastText = store.get("live.text", []);
let lastCanvas = null;
try { const s = store.get("live.canvas", null); if (s) lastCanvas = Uint8Array.from(atob(s), (ch) => ch.charCodeAt(0)); } catch (e) { lastCanvas = null; }
let keepTimer = 0;
function keepCanvas() {
  clearTimeout(keepTimer);
  keepTimer = setTimeout(() => {
    let s = "";
    for (let i = 0; i < lastCanvas.length; i += 4096) s += String.fromCharCode(...lastCanvas.subarray(i, i + 4096));
    store.set("live.canvas", btoa(s));
  }, 1000);
}
function remember(bytes) {
  const c = bytes[2] | (bytes[3] << 8);
  if (c === CMD.TEXT) {
    if (bytes[4] === 0) lastText = [];
    lastText.push([...bytes]);
    if (bytes[4] === bytes[5] - 1) store.set("live.text", lastText);
  } else if (c === CMD.PICTURE && bytes.length === 4 + npx() * 3) {
    lastCanvas = bytes.slice(4); keepCanvas();
  } else if (c === CMD.PIXELS) {
    if (!lastCanvas || lastCanvas.length !== npx() * 3) lastCanvas = new Uint8Array(npx() * 3);
    for (let i = 4; i + 5 <= bytes.length; i += 5)
      if (bytes[i] < size.w && bytes[i + 1] < size.h) lastCanvas.set(bytes.subarray(i + 2, i + 5), (bytes[i + 1] * size.w + bytes[i]) * 3);
    keepCanvas();
  } else if (c === CMD.CANVAS && bytes[4]) {
    lastCanvas = new Uint8Array(npx() * 3); keepCanvas();
  }
}

/* an animation the panel has, put into the virtual panel's store at the same slot (from this browser's copy) */
async function loadAnimation(slot, crc) {
  const have = cmd(CMD.ANIM_INFO, [slot, 0]);
  if (have && have.reply[4] === 1 && rd32(have.reply, 12) === crc) return true;
  const bytes = await getAnim(crc);
  if (!bytes || !vp) return false;
  const begun = cmd(CMD.ANIM_BEGIN, [slot, ...u32(bytes.length), 0]);
  if (!begun || begun.reply[4] !== 1) return false;
  let res = null;
  for (let off = 0; off < bytes.length; off += OPA.PIECE) {
    const piece = bytes.subarray(off, off + OPA.PIECE), payload = new Uint8Array(4 + piece.length);
    payload.set(u32(off)); payload.set(piece, 4);
    res = feed(packet(CMD.ANIM_DATA, payload));
  }
  return !!res && res.reply[4] === 2;                    // 2 = stored
}

/* ---- keeping it in step with the panel's status (0xF106 reply, see protocol.js) ---- */
function sync(r) {
  if (!vp || !panel.custom || panel.rescue) return;
  const v = cmd(CMD.STATUS).reply;
  if (r[8] !== v[8]) cmd(CMD.POWER, [r[8]]);
  if (r[7] !== v[7]) cmd(CMD.BRIGHTNESS, [r[7]]);
  if (r[9] !== v[9] || r[10] !== v[10] || Math.abs(r[11] - v[11]) > 2) cmd(CMD.TIME, [r[9], r[10], r[11], 0]);
  const mode = r[5], arg = r[6], flags = r[12];
  missing = null;
  switch (mode) {
  case MODE.EFFECT:
    if (v[5] !== mode || v[6] !== arg) {
      cmd(CMD.MODE, [MODE.EFFECT, arg]);
      if (flags & 2) cmd(CMD.AUTOPLAY, [1, r[15], 0]);
    } else if (((v[12] ^ flags) & 2) || ((flags & 2) && v[15] !== r[15])) cmd(CMD.AUTOPLAY, [flags & 2 ? 1 : 0, r[15], 0]);
    break;
  case MODE.CLOCK:
    if (v[5] !== mode || v[14] !== r[14] || ((v[12] ^ flags) & 12)) {
      const d = new Date();
      cmd(CMD.CLOCK, [r[14], flags & 4 ? 1 : 0, flags & 8 ? 1 : 0, d.getFullYear() % 100, d.getMonth() + 1, d.getDate(), d.getDay() || 7]);
    }
    break;
  case MODE.ANIM: {
    const all = !!(flags & 16);
    if (arg === 0xFF) { if (v[5] !== mode) cmd(CMD.MODE, [MODE.ANIM, 0xFF]); break; }
    if (v[5] === mode && (all ? v[12] & 16 : v[6] === arg)) break;
    const res = cmd(CMD.ANIM_PLAY, [all ? 0xFF : arg, 0]);
    if (!res || res.r !== 1) missing = arg;              // not in this browser: the list's picture stands in
    break; }
  case MODE.TEXT:
    if (v[5] !== mode) { if (lastText.length) lastText.forEach((p) => feed(Uint8Array.from(p))); else cmd(CMD.MODE, [mode, 0]); }
    break;
  case MODE.CANVAS:
    if (v[5] !== mode) { if (lastCanvas && lastCanvas.length === npx() * 3) cmd(CMD.PICTURE, [...lastCanvas]); else cmd(CMD.CANVAS, [1]); }
    break;
  default:
    if (v[5] !== mode) cmd(CMD.MODE, [mode, arg]);
  }
  synced = true;
}

/* ---- drawing it ---- */
let live = false, raf = 0, last = 0, still = null, welcome = false;
const thumbs = new Map();                                // slot -> RGB of the library picture

function caption() {
  if (!live) return;
  mirrorTag(panel.chWrite ? "live" : "idle");
  if (!panel.chWrite) mirrorNote(panel.state === "connecting" ? "Connecting…" : "The welcome screen a new panel shows.");
  else if (!previewable()) mirrorNote(`A ${sizeText()} panel. There is no live preview for this size yet.`);
  else if (!panel.custom) mirrorNote("The preview needs openipixelcolor on the panel.");
  else if (panel.rescue) mirrorNote("The panel is in rescue mode.");
  else mirrorNote(nowCaption + (missing != null ? " (made on another device: its first frame)" : ""));
}
function frame(t) {
  if (!live) return;
  raf = requestAnimationFrame(frame);
  if (t - last < 33) return;
  last = t;
  /* nothing connected: the first-start screen, as a new panel shows it (the firmware's own welcome) */
  const ready = vp && vpKey === sizeKey() && pix.length === npx() * 3;   /* the build for this size, loaded */
  const idle = ready && !panel.chWrite && panel.state !== "connecting";
  if (idle && !welcome) { vp.vp_init(now()); cmd(CMD.MODE, [MODE.WELCOME, 0]); welcome = true; }
  if (!idle) welcome = false;
  const on = idle || (ready && panel.chWrite && panel.custom && !panel.rescue && synced);
  if (!on) { if (still !== "dark") { pix.fill(0); drawMirror(); still = "dark"; } return; }
  still = null;
  const thumb = missing != null && thumbs.get(missing);
  if (thumb && thumb.length === pix.length) { pix.set(thumb); drawMirror(); return; }
  const n = npx() * 3, f = vp.vp_render(now()), src = new Uint8Array(vp.memory.buffer, f, n);
  const k = 0.3 + 0.7 * Math.min(100, vp.vp_bright()) / 100;     // dimmer when the panel is dimmer
  for (let i = 0; i < n; i++) pix[i] = src[i] * k;
  drawMirror();
}
function stopLive() { live = false; cancelAnimationFrame(raf); }
export function showLive() {
  if (live && mirrorOwner() === "panel") return;
  claimMirror("panel", stopLive);
  live = true; still = null;
  caption();
  raf = requestAnimationFrame(frame);
}

export async function initVirtual() {
  await loadVp();
  onPacket((bytes) => { remember(bytes); feed(bytes); });
  on("connecting", () => { synced = false; missing = null; welcome = false; if (vp) vp.vp_init(now()); caption(); });
  on("state", caption);
  on("size", async () => { still = null; await loadVp(); if (panel.status) sync(panel.status); caption(); });
  on("status", (r) => { sync(r); caption(); });
  on("now", (text) => { nowCaption = text; caption(); });
  on("library", async (items) => {
    for (const it of items) {
      if (await loadAnimation(it.slot, it.crc)) thumbs.delete(it.slot);
      else if (it.thumb) thumbs.set(it.slot, await rgbOfImage(it.thumb).catch(() => null));
    }
    if (panel.status) sync(panel.status);
  });
  on("show-live", showLive);
}

async function rgbOfImage(url) {
  const img = new Image();
  img.src = url;
  await img.decode();
  const c = document.createElement("canvas");
  c.width = size.w; c.height = size.h;
  const x = c.getContext("2d", { willReadFrequently: true });
  x.drawImage(img, 0, 0, size.w, size.h);
  const d = x.getImageData(0, 0, size.w, size.h).data, o = new Uint8Array(npx() * 3);
  for (let i = 0; i < npx(); i++) { o[i * 3] = d[i * 4]; o[i * 3 + 1] = d[i * 4 + 1]; o[i * 3 + 2] = d[i * 4 + 2]; }
  return o;
}

/* ---- the text playlist on panels other than 32 x 32 (views/textpreview.js draws the 32 x 32 one itself) ----
   A second copy of this size's panel code gets the messages as the panel will and draws them. */
let tp = null, tpRaf = 0, tpLast = 0;
export async function textPreview(packets) {
  stopTextPreviewWasm();
  const key = sizeKey();
  if (!(key in WASM)) return false;
  try {
    const t = (await WebAssembly.instantiate(await moduleFor(key), {})).exports;
    t.vp_init(now());
    for (const p of packets) {
      new Uint8Array(t.memory.buffer).set(p, t.vp_in());
      t.vp_cmd(p.length, now());
    }
    tp = t;
  } catch (e) { return false; }
  const step = (ts) => {
    if (!tp || sizeKey() !== key || pix.length !== npx() * 3) return;
    tpRaf = requestAnimationFrame(step);
    if (ts - tpLast < 24) return;
    tpLast = ts;
    pix.set(new Uint8Array(tp.memory.buffer, tp.vp_render(now()), npx() * 3));
    drawMirror();
  };
  tpRaf = requestAnimationFrame(step);
  return true;
}
export function stopTextPreviewWasm() { tp = null; cancelAnimationFrame(tpRaf); }
