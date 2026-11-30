// The hidden debug menu: hold Ctrl and Shift (Cmd and Shift on a Mac) and click the logo five times. It shows
// what the page knows about the panel, previews the dialogs and notices without their effects, can pretend a
// panel is connected, and has a few tools for testing. Nothing in it sends anything to the panel.
import { $$, el, on, store } from "./core.js?v=d1c7ae4";
import { panel, supported, pretending, pretendConnect, disconnect, PRETEND_REFUSED } from "./ble.js?v=d1c7ae4";
import { size, sizeText } from "./size.js?v=d1c7ae4";
import { CMD, healthText, versionLevel, u32 } from "./protocol.js?v=d1c7ae4";
import { toast, toastError } from "./toast.js?v=d1c7ae4";
import { log, logEverything, loggingEverything } from "./log.js?v=d1c7ae4";
import { dialog, dlgButton, dlgFacts, dlgSection } from "./dialog.js?v=d1c7ae4";
import { latest, fwDebug, boardName } from "./firmware.js?v=d1c7ae4";

const CLICKS = 5, WITHIN = 1500;                       /* five clicks, each within 1.5 s of the last */
let liveFacts = null;                                  /* the facts in the open menu, kept up to date */

/* ---- pretend a panel is connected: the whole page behaves as with that panel (Device card, install and its
   warnings, model check, update notice, previews and tiles at its size, Storage, live preview). ble.js answers
   the requests the page makes by itself from the preset and refuses everything else; nothing goes to
   Bluetooth, installs included. ---- */
const stock = (key, label, version, type, adv = null, bt = "1.05") => ({ key, label, version, type, adv, bt, custom: false });
/* openipixelcolor: version "now" (the latest release, 108 or later where the board needs it) or "older" */
const ours = (key, label, family, type, w, h, more = {}) =>
  ({ key, label, family, type, w, h, pw: w, ph: h, version: "now", bt: "1.05", custom: true, ...more });
const PRETEND = [
  ["Stock firmware", [
    stock("mv3", "MVSilicon 32 × 32, stock 3.17 (tested)", "3.17", 0x81),
    stock("mv8", "MVSilicon 32 × 32, stock 8.10", "8.10", 0x81),
    stock("mv13", "MVSilicon 32 × 32, stock 13.05", "13.05", 0x81),
    stock("mv2", "MVSilicon 64 × 64, stock 2.16", "2.16", 0x80),
    stock("mv5", "MVSilicon 64 × 64, stock 5.12", "5.12", 0x80),
    stock("jl17", "JieLi 32 × 16, stock 17.16", "17.16", 0x82, "0001/06", "1.06"),
    stock("jl18", "JieLi 96 × 16, stock 18.21", "18.21", 0x84, "0001/07", "1.07"),
    stock("jl23", "JieLi 48 × 24, stock 23.11", "23.11", 0x89, "0001/15", "1.15"),
    stock("jl23x", "JieLi 48 × 24, stock 23.11, other IDs", "23.11", 0x89, "0001/57", "1.15"),
    stock("jl29", "JieLi 192 × 32, stock 29.12 (not released)", "29.12", 0x8f, "0001/22", "1.22"),
    stock("unknown", "Unknown model 0xA5, stock 3.17", "3.17", 0xa5),
    stock("nobuild", "64 × 16, stock 11.04 (no build)", "11.04", 0x83),
  ]],
  ["openipixelcolor", [
    ours("oi32", "32 × 32, the latest version", 3, 0x81, 32, 32),
    ours("oi32old", "32 × 32, an older version (update notice)", 3, 0x81, 32, 32, { version: "older" }),
    ours("oi32rescue", "32 × 32, rescue mode", 3, 0x81, 32, 32, { rescue: 2 }),
    ours("oi64", "MVSilicon 64 × 64 (stock 5.x board)", 5, 0x80, 32, 32, { pw: 64, ph: 64, min: 108 }),
    ours("oi17", "JieLi 32 × 16", 17, 0x82, 32, 16, { min: 108 }),
    ours("oi18", "JieLi 96 × 16", 18, 0x84, 96, 16, { min: 108 }),
    ours("oi23", "JieLi 48 × 24", 23, 0x89, 48, 24, { min: 108 }),
  ]],
];
const presetByKey = (key) => PRETEND.flatMap(([, list]) => list).find((p) => p.key === key) || null;

/* a reply as the panel sends it: length, command, then the status byte and the rest */
function reply(cmd, bytes) {
  const r = new Uint8Array(4 + bytes.length);
  r[0] = r.length; r[2] = cmd & 255; r[3] = cmd >> 8;
  r.set(bytes, 4);
  return r;
}
function fakePanel(preset) {
  const now = latest ? latest.version : "108";
  let version = preset.version;
  if (preset.custom) {
    const level = Math.max(versionLevel(now), preset.min || 0);
    version = String(preset.version === "older" ? level - 1 : level);
  }
  const level = preset.custom ? versionLevel(version) : 0, t0 = Date.now(), le16 = (v) => [v & 255, v >> 8];
  const answer = (bytes) => {
    const cmd = bytes[2] | (bytes[3] << 8), t = new Date();
    if (cmd === CMD.TIME) return reply(cmd, [preset.type, 0, 0, 0, 0, 1]);
    if (cmd === CMD.VERSION) {
      const [maj, min] = preset.custom ? (level > 254 ? [255, level - 255] : [level, 0]) : version.split(".").map(Number);
      return reply(cmd, [maj, min, ...preset.bt.split(".").map(Number)]);
    }
    if (!preset.custom) return null;                   /* the stock firmware: nothing else the page asks by itself */
    switch (cmd) {
    case CMD.DIAG: return reply(cmd, [1, preset.rescue || 0, preset.rescue ? 3 : 0, preset.rescue ? 2 : 0,
      ...u32(preset.rescue ? 0x0001a2b4 : 0), ...u32(Math.floor((Date.now() - t0) / 1000) + 600)]);
    case CMD.PANEL_INFO: return reply(cmd, [1, ...le16(preset.w), ...le16(preset.h), preset.pw > 32 ? 2 : 1, preset.type,
      ...(level >= 108 ? [preset.family, ...le16(preset.pw), ...le16(preset.ph)] : [])]);
    case CMD.STATUS: return reply(cmd, [1, 0, 0, 60, 1, t.getHours(), t.getMinutes(), t.getSeconds(), 1 | 4 | 8, 0, 0, 30]);
    case CMD.SAVED: return reply(cmd, [1, ...u32(1), 0, 0, 1, 0]);
    case CMD.ANIM_LIST: return reply(cmd, [1, 127, 32, 0, 0, 0, 0, 0, 0, 0, 0, ((bytes[4] || 0) << 4) | 2]);   /* the extra chip, empty */
    default: return null;
    }
  };
  const refuse = () => Promise.reject(new Error(PRETEND_REFUSED));
  const device = { id: `pretend-${preset.key}`, name: "Pretend panel", addEventListener() {}, removeEventListener() {},
    gatt: { connected: true, connect: refuse, disconnect() {}, getPrimaryService: refuse } };
  const fake = {
    device, reply: answer,
    /* the model check: the IDs this panel advertises are in the filtered list or not (not: nothing picked) */
    async checkIds(ids) {
      if (ids !== preset.adv) { disconnect(); return false; }
      store.set(`ids.${device.id}`, ids);
      await pretendConnect(fake);
      return true;
    },
  };
  return fake;
}
async function startPretending(key) {
  const preset = presetByKey(key);
  if (!preset) return;
  store.set("debug.pretend", key);
  store.del(`ids.pretend-${key}`);                      /* each time as a panel the page hasn't checked yet */
  log(`Pretend panel: ${preset.custom ? `openipixelcolor on ${preset.label}` : preset.label}. Nothing is sent to Bluetooth.`);
  await pretendConnect(fakePanel(preset));
}

function facts() {
  const on = !!panel.chWrite, p = fwDebug.panelInfo(), ok = on && fwDebug.canInstall(), b = on ? fwDebug.panelBoard() : null;
  return [
    ["Connection", on ? (pretending() ? "Pretend panel" : "Connected") : panel.state === "connecting" ? "Connecting" : "Not connected",
      on && pretending() ? "warn" : null],
    ["Firmware", !on ? "–" : panel.custom ? `openipixelcolor ${panel.version}${panel.rescue ? " (rescue mode)" : ""}` : `Stock ${panel.version}`],
    ["Model", !on ? "–" : p.model ? `${p.model}, ${size.known ? sizeText() : "size unknown"}` : "Unknown"],
    ["Board", !on ? "–" : b ? `${boardName(b)} (family ${b.family}), ${b.tested ? "tested" : "not tested"}` : `family ${panel.family ?? "?"}, no build`,
      on && b && !b.tested ? "warn" : null],
    ["Bluetooth module", on && panel.btVersion ? panel.btVersion : "–"],
    ["Health", on && panel.health ? healthText(panel.health) : "–"],
    ["Install", !on ? "–" : ok ? "Allowed" : "Turned off: not supported", on && !ok ? "warn" : null],
    ["Latest release", latest ? `${latest.version}, ${new Date(latest.date).toLocaleDateString()}` : "Not loaded"],
  ];
}
function refresh() {
  if (!liveFacts || !liveFacts.isConnected) return;
  const n = dlgFacts(facts());
  liveFacts.replaceWith(n);
  liveFacts = n;
}

/* for a bug report: the page, the browser and the panel's details; not its name or Bluetooth address */
function report() {
  const p = fwDebug.panelInfo();
  return JSON.stringify({
    time: new Date().toISOString(),
    page: location.origin + location.pathname,
    browser: navigator.userAgent,
    webBluetooth: supported,
    pretendPanel: pretending(),
    panel: panel.chWrite ? {
      firmware: panel.version, openipixelcolor: panel.custom, rescueMode: panel.rescue, model: p.model,
      family: panel.family, panel: `${panel.panelW} x ${panel.panelH}`,
      size: `${size.w} x ${size.h}`, sizeKnown: size.known, bluetoothModule: panel.btVersion,
      health: panel.health ? healthText(panel.health) : null, installAllowed: fwDebug.canInstall(),
    } : null,
    latestRelease: latest ? latest.version : null,
  }, null, 2);
}

function sampleNotices() {
  toast("This is how the page tells you something.", { title: "A notice" });
  toast("Done.", { kind: "ok" });
  toastError("This is a sample error. Nothing went wrong.");
}

export function openDebug() {
  const back = (how) => { if (how === undefined || how === "close") openDebug(); };   /* previews come back here */
  const status = el("p", { class: "dlg-note", role: "status" });
  const say = (t) => { status.textContent = t; };
  const everything = el("input", { type: "checkbox", checked: loggingEverything() });
  everything.addEventListener("change", () => {
    logEverything(everything.checked);
    log(everything.checked ? "Logging every message and reply" : "Logging the usual messages");
    say(everything.checked ? "The activity log now shows every message and reply." : "The activity log is back to the usual.");
  });
  /* for testers of a board that isn't released (boards.json release false), or of a JieLi panel on its stock
     firmware (installing on those is paused, firmware.js): this page only, off at every load */
  const unrel = el("input", { type: "checkbox", checked: fwDebug.unreleasedAllowed() });
  unrel.addEventListener("change", () => {
    fwDebug.allowUnreleased(unrel.checked);
    log(unrel.checked ? "Installing on unreleased boards is allowed on this page" : "Installing on unreleased boards is off again");
    say(unrel.checked ? "Unreleased boards (the 192 × 32), and JieLi panels on their stock firmware, can be installed " +
      "until the page is reloaded. Each install asks first."
      : "Unreleased boards can't be installed again.");
    refresh();
  });
  const check = dlgButton("Check for a release", async () => {
    check.disabled = true; say("Checking…");
    try { const l = await fwDebug.checkRelease(); say(l ? `Latest release: ${l.version}.` : "No release found."); }
    catch (e) { say("Couldn't check: the page is offline, or the release list didn't load."); }
    check.disabled = false; refresh();
  });
  liveFacts = dlgFacts(facts());
  const pick = el("select", { "aria-label": "Panel to pretend" },
    PRETEND.map(([group, list]) => el("optgroup", { label: group }, list.map((p) => el("option", { value: p.key }, p.label)))));
  pick.value = store.get("debug.pretend", "mv3");
  if (!pick.value) pick.value = "mv3";
  const stop = dlgButton("Stop pretending", () => { disconnect(); stop.disabled = true; refresh(); say("Not connected."); });
  stop.disabled = !pretending();
  const d = dialog({
    tone: "info",
    icon: "debug",
    wide: true,
    title: "Debug",
    text: "For testing this page. Nothing here sends anything to the panel.",
    body: [
      liveFacts,
      dlgSection("Show",
        el("div", { class: "dlg-grid" },
          dlgButton("Update dialog", () => fwDebug.previewUpdate(back)),
          dlgButton("Not supported dialog", () => fwDebug.previewNotSupported(back)),
          dlgButton("Paused JieLi dialog", () => fwDebug.previewPaused(back)),
          dlgButton("Untested panel warning", () => fwDebug.previewRisk(back)),
          dlgButton("Model check", () => fwDebug.previewCheckIds(back)),
          dlgButton("Stock firmware notice", () => { d.close(); fwDebug.previewStockHint(); }),
          dlgButton("Sample notices", () => { d.close(); sampleNotices(); }))),
      dlgSection("Pretend a panel is connected",
        el("p", { class: "dlg-note" }, "The page behaves as with this panel. Nothing goes to Bluetooth: sending and installing are refused."),
        pick,
        el("div", { class: "dlg-grid" },
          dlgButton("Pretend", () => { d.close(); startPretending(pick.value); }, { primary: true }),
          stop)),
      dlgSection("Tools",
        el("label", { class: "switch dlg-switch" }, everything, "Log every message and reply"),
        el("label", { class: "switch dlg-switch" }, unrel, "Allow installing unreleased boards and paused JieLi panels"),
        el("div", { class: "dlg-grid" },
          check,
          dlgButton("Reset dismissed notices", () => {
            fwDebug.resetNotices();
            say("Later, Skip this version and the other notices will show again on the next connection.");
          }),
          dlgButton("Copy debug info", async () => {
            try { await navigator.clipboard.writeText(report()); say("Copied the page, browser and panel details (not the panel's name or address)."); }
            catch (e) { say("Couldn't copy: the browser didn't allow it."); }
          })),
        status),
    ],
    actions: [dlgButton("Close", () => d.close(), { primary: true })],
    onClose: () => { liveFacts = null; },
  });
}

export function initDebug() {
  let n = 0, t = 0;
  const click = (e) => {
    if (!e.shiftKey || !(e.ctrlKey || e.metaKey)) { n = 0; return; }
    e.preventDefault();
    const now = performance.now();
    n = now - t < WITHIN ? n + 1 : 1;
    t = now;
    if (n >= CLICKS) { n = 0; openDebug(); }
  };
  /* the logo top left (the rail), or at the top of the device column when the rail is a bottom bar */
  for (const logo of $$(".rail .mark, .dev-brand > img")) {
    logo.addEventListener("click", click);
    logo.addEventListener("mousedown", (e) => { if (e.shiftKey) e.preventDefault(); });   /* no text selection */
  }
  on("state", refresh);
  on("connected", refresh);
  on("release", refresh);
}
