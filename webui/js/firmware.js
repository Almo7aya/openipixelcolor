// Firmware install over Bluetooth (same rules as tools/ble/ota_flash_guarded.py). The Device card shows what
// the panel runs and the latest release, with one button for what to do (update, install, reinstall); a
// different file (the build on this computer, any .bin) can be chosen instead. Each install: 12 KB blocks
// that must each be confirmed, the restart, connect again, check the version. Also the flash self-test and
// the update notice.
import { $, $$, el, on, emit, store, kb } from "./core.js";
import { CMD, packet, u32, rd32, crc32, sameBytes, fwVersionOf, healthText, versionLevel, newerVersion,
         fwEncode, fwDecode, hasImageHeader, OTA_CHUNK } from "./protocol.js";
import { panel, rawSend, send, idle, reconnect, disconnect, refreshStatus, connect, supported,
         checkAdvertisedIds, writePanel, onNotification } from "./ble.js";
import { size, sizeText } from "./size.js";
import { toast, toastError } from "./toast.js";
import { dialog, dlgButton, dlgFacts } from "./dialog.js";
import { jlUpdate, JlUpdateError } from "./jlota.js";
import { pullUpdate } from "./pullota.js";
import { readUfw, ufwHeader } from "./jlufw.js";

/* Boards: one build per firmware family (firmware/boards.json; latest.json lists them with their files).
   The family is the major number of the stock firmware (3.17 -> 3), or what openipixelcolor reports (ble.js).
   A stock panel gets a build only if its family has one and its model byte fits: another panel could take
   the update and then never start again. Where other models share the family, the IDs in the panel's
   advertisement must match too (ids, checked in the device list). A panel that runs openipixelcolor is its
   board already. Builds not tried on a real panel yet ask first (riskConfirm). The boards below are known
   even before latest.json is loaded or when the release has no file for them (a file can still be chosen):
   the boards of firmware/boards.json, in its order (tools/ci/check_webui.js compares them). JieLi boards
   (chip "jieli") take a .ufw through JieLi's own update service (jlota.js), or the panel pulls it piece by
   piece (update "pull", the 192 x 32: pullota.js). A board with release false is known (its files are told
   apart), but nothing is installed on it unless the debug menu's switch for unreleased boards is on. */
const FALLBACK_BOARDS = [
  { family: 3, chip: "mvsilicon", panel: "32x32", models: [0x81], tested: true },
  { family: 8, chip: "mvsilicon", panel: "32x32", models: [0x81], tested: false },
  { family: 13, chip: "mvsilicon", panel: "32x32", models: [0x81], tested: false },
  { family: 2, chip: "mvsilicon", panel: "64x64", models: [0x00, 0x80], tested: false },
  { family: 4, chip: "mvsilicon", panel: "64x64", models: [0x00, 0x80], tested: false },
  { family: 5, chip: "mvsilicon", panel: "64x64", models: [0x80], tested: false },
  { family: 7, chip: "mvsilicon", panel: "64x64", models: [0x80], tested: false },
  { family: 10, chip: "mvsilicon", panel: "64x64", models: [0x80], tested: false },
  { family: 16, chip: "mvsilicon", panel: "64x64", models: [0x80], tested: false },
  { family: 11, chip: "jieli", panel: "32x32", models: [0x81], tested: false, ids: "0034/01", key: 0xdb62, pid: "" },
  { family: 17, chip: "jieli", panel: "32x16", models: [0x82], tested: false, ids: "0001/06", key: 0xdb62, pid: "TR2311R003" },
  { family: 18, chip: "jieli", panel: "96x16", models: [0x84], tested: false, ids: "0001/07", key: 0xdb62, pid: "TR2311R002" },
  { family: 23, chip: "jieli", panel: "48x24", models: [0x89], tested: false, ids: "0001/15", key: 0xdb62, pid: "TR2410R003" },
  { family: 24, chip: "jieli", panel: "64x32", models: [0x8a], tested: false, ids: "0001/16", key: 0xdb62, pid: "TR2410R004" },
  { family: 29, chip: "jieli", panel: "192x32", models: [0x8f], tested: false, ids: "0001/22", key: 0xdb62, pid: "TR2412R011",
    update: "pull" },
];
let unreleased = false;                               /* the debug menu's switch, for this page only */
const released = (b) => b.release !== false || unreleased;
const boards = () => {
  const list = latest && latest.boards ? [...latest.boards] : [];
  for (const b of FALLBACK_BOARDS) if (!list.some((x) => x.family === b.family)) list.push(b);
  return list;
};
const boardFor = (family) => boards().find((b) => b.family === family) || null;
const panelBoard = () => (panel.family == null ? null : boardFor(panel.family));
const isJieli = (b) => !!b && b.chip === "jieli";
/* what people call a board: chip and size, and the stock version where boards share both (as the files) */
const CHIPS = { mvsilicon: "MVSilicon", jieli: "JieLi" };
export const boardName = (b) => {
  const twins = boards().filter((x) => x.chip === b.chip && x.panel === b.panel).length > 1;
  return `${CHIPS[b.chip] || "MVSilicon"}, ${b.panel.replace("x", " × ")}${twins ? `, stock ${b.family}.x` : ""}`;
};
const familyName = (f) => (boardFor(f) ? boardName(boardFor(f)) : `stock ${f}.x`);
/* the connected panel's board, for other views (Storage draws the memory by it) */
export const connectedBoard = () => (panel.chWrite ? panelBoard() : null);
const fitsModel = (b) => !!b && (b.models || []).includes(panel.type);
/* JieLi panels on their stock firmware: installing openipixelcolor is paused. It installs (the stock firmware
   writes it into the empty half of the flash), but on many of these panels nothing can be installed after it,
   not even the vendor's firmware: JieLi's update code erases the start of the other half with a command (page
   erase, 0x81) their flash chips ignore, so every later update fails its check, and getting the panel back
   takes a USB programmer (issue #1). Panels already running openipixelcolor can still try updates: a failed
   one leaves them as they are. The debug menu's switch for unreleased boards lifts the pause on this page. */
const JIELI_PAUSED = true;
const ISSUE_1 = "https://github.com/Almo7aya/openipixelcolor/issues/1";
const jieliPaused = (b) => JIELI_PAUSED && isJieli(b) && !panel.custom && !unreleased;
const canInstall = () => {
  const b = panelBoard();
  if (b && !released(b)) return false;
  if (b && jieliPaused(b)) return false;
  if (panel.custom) return true;
  return fitsModel(b) && (!b.ids || panel.ids === b.ids);
};
/* a stock panel whose family other models share, not checked yet: the board to check it for ("other", stored
   by earlier versions of the page when the check found nothing, counts as not checked) */
const idsToCheck = () => {
  const b = panel.custom || jieliPaused(panelBoard()) ? null : panelBoard();
  return fitsModel(b) && released(b) && b.ids && panel.ids !== b.ids ? b : null;
};
const idsOf = (b) => { const [c, p] = b.ids.split("/"); return { cid: [Number(c.slice(0, 2)), Number(c.slice(2))], pid: Number(p) }; };
/* Before installing on a board nobody has tried yet: what it is, the risk, and an explicit "I understand".
   build: the file is openipixelcolor's build for it (else another firmware, for example the vendor's).
   Resolves to true to go ahead. */
function riskConfirm(b, onClose, build = true) {
  return new Promise((resolve) => {
    let yes = false;
    const tick = el("input", { type: "checkbox" });
    const go = dlgButton("Install", () => { yes = true; d.close(); }, { primary: true });
    go.disabled = true;
    tick.addEventListener("change", () => { go.disabled = !tick.checked; });
    const cancel = dlgButton("Cancel", () => d.close());
    const d = dialog({
      tone: "warn",
      icon: "warn",
      title: "This panel hasn't been tested",
      text: (build ? "The build for this panel was made from what its own firmware does, but nobody has tried it on " +
        "one yet. " : "Nobody has installed firmware on this kind of panel from this page yet. ") +
        (isJieli(b) ? "If it doesn't start, getting the panel back takes JieLi's USB updater (a small " +
        "programming tool) and the vendor's firmware." : "If it doesn't start, the panel may not be recoverable: " +
        "these panels have no programming port."),
      body: [
        dlgFacts([["Panel", boardName(b)]]),
        el("label", { class: "dlg-check" }, tick, "I understand: I install it at my own risk"),
      ],
      actions: [cancel, go],
      focus: cancel,
      onClose: () => { resolve(yes); if (onClose) onClose(); },
    });
  });
}
/* the board a chosen or downloaded file is for: its tag (main.c), or family 3 for openipixelcolor before
   108; null for other firmware (the vendor's) */
function fileFamily(raw) {
  const t = new TextDecoder("latin1").decode(raw);
  const m = t.match(/openipixelcolor \d+ board f(\d+) \d+x\d+/);
  return m ? Number(m[1]) : /openipixelcolor \d+/.test(t) ? 3 : null;
}
/* what the page knows about the connected panel: size (when the model is known), model byte, versions */
const panelInfo = () => ({
  size: size.known ? sizeText() : "", model: panel.type != null ? `0x${panel.type.toString(16).padStart(2, "0")}` : "",
  firmware: panel.version, bt: panel.btVersion, custom: panel.custom,   /* custom: openipixelcolor on an unreleased board */
});
const firmwareText = (p) => (p.custom ? `openipixelcolor ${p.firmware}` : `stock firmware ${p.firmware}`);
const panelText = (p) => `${p.size || (p.model ? `Model ${p.model}, size unknown` : "Unknown model")}, ${firmwareText(p)}`;
/* a new issue from .github/ISSUE_TEMPLATE/new-panel.yml, with what the page knows about the panel filled in
   (the form's field ids are the query keys); nothing that identifies the panel or its owner */
function reportLink(p) {
  const title = p.size ? `Support for the ${p.size} panel (stock firmware ${p.firmware})`
    : `Support for another panel (model ${p.model || "unknown"}, stock firmware ${p.firmware})`;
  return "https://github.com/Almo7aya/openipixelcolor/issues/new?" + new URLSearchParams({ template: "new-panel.yml",
    title, size: p.size, model: p.model, firmware: p.firmware, bt: p.bt });
}
function notSupportedDialog(p, onClose) {
  const close = dlgButton("Close", () => d.close());
  const d = dialog({
    tone: "warn",
    icon: "warn",
    title: "This panel isn't supported yet",
    text: "We'd be happy to add support for it. Until then, installing is turned off to keep the panel safe.",
    body: [dlgFacts([p.size ? ["Size", p.size] : ["Model", p.model || "Unknown"],
      ["Firmware", p.custom ? `openipixelcolor ${p.firmware}` : `Stock ${p.firmware}`]])],
    actions: [close, dlgButton("Report on GitHub", () => d.close(), { primary: true, href: reportLink(p), icon: "i-github" })],
    focus: close,
    onClose,
  });
}
/* Some families come in more than one model: the IDs in the panel's advertisement tell them apart, and the
   browser shows them only in a device list filtered to them (ble.js checkAdvertisedIds). */
function checkIdsDialog(b, onClose, preview = false) {
  const info = panelInfo();                          /* the check lets the panel go: keep what we know */
  const later = dlgButton("Not now", () => d.close());
  const d = dialog({
    tone: "info",
    icon: "warn",
    title: "Which model is this?",
    text: [`Panels with stock firmware ${b.family}.x come in more than one model, and openipixelcolor has a build ` +
      "for one of them. The browser can only tell them apart in its device list.",
      "Check the model: the panel disconnects, and the list shows only the model the build is for. " +
      "If your panel is in it, pick it."],
    body: [dlgFacts([info.size ? ["Size", info.size] : ["Model", info.model || "Unknown"], ["Firmware", `Stock ${info.firmware}`]])],
    actions: [later, dlgButton("Check the model", () => {
      d.close();
      if (preview) { toast("Preview only: the panel wasn't checked."); return; }
      const { cid, pid } = idsOf(b);
      checkAdvertisedIds(cid, pid).then((ok) => {
        /* not picked: maybe not in the list, maybe the list was closed; asked again next time */
        if (ok) toast("This is the model the build is for. You can install it under Device.", { kind: "ok" });
        else toast("The model wasn't checked. If your panel wasn't in the list, it's another model, which isn't supported yet.",
          { title: "Not checked" });
      });
    }, { primary: true })],
    focus: later,
    onClose,
  });
}

/* shown once per connection when such a panel connects, and from Details on the Device card */
let nopeShown = false, lastDeviceId = null;
function showNotSupported() {
  nopeShown = true;
  const b = idsToCheck();
  if (b) checkIdsDialog(b);
  else if (jieliPaused(panelBoard())) pausedDialog(panelBoard());
  else notSupportedDialog(panelInfo());
}
function pausedDialog(b, onClose) {
  const close = dlgButton("Close", () => d.close());
  const d = dialog({
    tone: "warn",
    icon: "warn",
    title: "Installing on this panel is paused",
    text: ["openipixelcolor installs on this panel, but on many of these panels nothing can be installed after " +
      "it, not even the panel's own firmware: JieLi's update code erases part of the flash in a way their flash " +
      "chips ignore. Getting such a panel back takes a USB programmer.",
      "Installing stays off until that's fixed. Follow issue #1 on GitHub for news."],
    body: [dlgFacts([["Panel", boardName(b)], ["Firmware", `Stock ${panel.version || "?"}`]])],
    actions: [close, dlgButton("Issue #1 on GitHub", () => d.close(), { primary: true, href: ISSUE_1, icon: "i-github" })],
    focus: close,
    onClose,
  });
}

/* Releases: the CI puts the latest one next to the hosted page (firmware/latest.json + the update file).
   Served by webui/serve.py on this computer, the page reads the hosted copy instead (GitHub Pages allows
   that) and also offers the local build (firmware/build/fw.ota.bin). */
const HOSTED_PAGE = "https://almo7aya.dev/openipixelcolor/";
const LOCAL_BUILD = "local-build/fw.ota.bin", localJieli = (b) => `local-build/jieli-${b.panel}.ufw`;
const localBuild = () => (isJieli(panelBoard()) ? localJieli(panelBoard()) : LOCAL_BUILD);   /* for the connected panel */
const onThisComputer = /^(localhost|127\.0\.0\.1|\[::1\])$/.test(location.hostname);
const RELEASES = (onThisComputer ? HOSTED_PAGE : "") + "firmware/";

/* what the Install button installs: the latest release (fetched when it's clicked) unless a file was chosen
   under "Install a different file" */
const fw = { data: null, version: null, family: null, format: "ota", name: "", source: "release" };   // data: the encoded file / the .ufw
export let latest = null;                             // { version, tag, file, size, date, release, boards }

/* ---- what is chosen ---- */
/* a JieLi update file: the board it is for (its product ID, opened with the board's key) and what it holds */
function chooseUfw(bytes) {
  for (const b of boards().filter(isJieli)) {
    const r = readUfw(bytes, b.key);
    if (!r || r.pid !== b.pid) continue;
    if (!b.pid && (!r.tag || r.tag.family !== b.family)) continue;
    fw.family = b.family;
    fw.version = r.tag ? r.tag.version : null;
    const size = b.panel.replace("x", " × ");
    if (!r.app) return { ok: false, kind: `An update file for ${size} panels that can't be read.` };
    return { ok: true, kind: r.tag ? `openipixelcolor ${r.tag.version} (${boardName(b)})`
      : `Other firmware for ${size} panels (for example the vendor's)` };
  }
  return { ok: false, kind: "An update file for another panel." };
}
function choose(bytes, name, source = "file") {
  let raw = null, enc = null, kind, ok = false;
  fw.version = null; fw.family = null; fw.format = "ota";
  if (ufwHeader(bytes)) {
    fw.format = "ufw";
    ({ ok, kind } = chooseUfw(bytes));
    enc = bytes;
    raw = bytes;
  } else if (hasImageHeader(bytes)) { raw = bytes; enc = fwEncode(bytes); }
  else { const d = fwDecode(bytes); if (hasImageHeader(d)) { raw = d; enc = bytes; } }
  if (fw.format === "ufw") { /* decided above */ }
  else if (!raw) kind = "Not a firmware file for this panel.";
  else if (raw.length > 0xF7800) kind = "Too big for this panel.";
  else {
    const m = new TextDecoder("latin1").decode(raw).match(/openipixelcolor (\d+(?:\.\d\d)?)\b/);
    fw.version = m ? m[1] : null;
    fw.family = fileFamily(raw);
    const b = fw.family != null ? boardFor(fw.family) : null;
    kind = !m ? "Other firmware for this panel (for example the vendor's)"
      : `openipixelcolor ${m[1]} (${familyName(fw.family)})`;
    ok = true;
  }
  fw.source = source;
  if (source === "file") {
    $("#fwFacts").hidden = false;
    $("#fwName").textContent = name;
    $("#fwSize").textContent = kb(bytes.length);
    $("#fwKind").textContent = kind;
    $("#fwKind").classList.toggle("bad", !ok);
    $("#fwBack").hidden = !latest;
  } else { $("#fwFacts").hidden = true; $("#fwBack").hidden = true; }   /* the release replaces a chosen file */
  $("#fwTwice").disabled = !fw.version;
  fw.data = ok ? enc : null;
  fw.name = name;
  disarm();
  render();
  return ok;
}
/* the latest release's file for the connected panel's board */
async function chooseRelease() {
  const b = panelBoard(), file = b && (b.file || (b.family === 3 && latest.file));
  if (!file) throw new Error("The latest release has no file for this panel.");
  const r = await fetch(RELEASES + encodeURIComponent(file), { cache: "no-store" });
  if (!r.ok) throw new Error("Couldn't download the release. Reload and try again.");
  return choose(new Uint8Array(await r.arrayBuffer()), `${file} (latest release)`, "release") &&
    fw.version === latest.version && fw.family === b.family;
}
/* the board of what is about to be installed (the panel's for another firmware), when it hasn't been tried on
   a real panel; else null */
const untestedTarget = () => {
  const b = boardFor(fw.family != null ? fw.family : panel.family);
  return b && !b.tested ? b : null;
};
function backToRelease() {
  fw.source = "release"; fw.data = null; fw.version = latest ? latest.version : null; fw.family = null; fw.format = "ota";
  $("#fwFacts").hidden = true; $("#fwBack").hidden = true;
  disarm(); render();
}

/* ---- the steps shown while installing: check, send, restart, verify ---- */
function step(name, state) {
  const li = $(`#fwSteps [data-step="${name}"]`);
  if (li) li.dataset.state = state;
}
function resetSteps(round, rounds) {
  $("#fwRun").hidden = false;
  $$("#fwSteps li").forEach((li) => { li.dataset.state = ""; });
  $("#fwRound").textContent = rounds > 1 ? `Round ${round} of ${rounds}${round === 2 ? ": the new firmware installs itself" : ""}` : "";
}
function log(msg, err) {
  $("#fwRun").hidden = false;
  $("#fwLog").prepend(el("li", { class: err ? "err" : null }, msg));
  emit("install", { msg, err: !!err });
}

/* ---- sending ---- */
function expectAnswer(r, expect) {
  if (expect && !sameBytes([...r.slice(0, expect.length)], expect)) throw new Error(`Unexpected answer ${[...r].map((b) => b.toString(16).padStart(2, "0")).join(" ")}`);
  return r;
}
async function frame(cmd, payload, expect, timeout = 20000) {
  return expectAnswer(await rawSend(packet(cmd, payload), timeout), expect);
}
/* st.heard: the panel answered the first update command, so it restarts 10 s after the last one */
async function otaSend(data, st) {
  const n = Math.ceil(data.length / OTA_CHUNK), prog = $("#fwProg");
  prog.hidden = false; prog.max = n; prog.value = 0;
  const r = await rawSend(packet(CMD.OTA_BEGIN, [n, ...u32(crc32(data)), ...u32(data.length)]), 10000);
  st.heard = true;
  expectAnswer(r, [5, 0, 0, 0xC0, 1]);
  for (let i = 0; i < n; i++) {
    const chunk = data.slice(i * OTA_CHUNK, (i + 1) * OTA_CHUNK);
    await frame(CMD.OTA_CHUNK, [i, ...u32(crc32(chunk)), ...u32(chunk.length), ...chunk], [5, 0, 1, 0xC0, 1], 30000);
    prog.value = i + 1;
    emit("install-progress", { done: i + 1, total: n });
  }
}

/* JieLi boards: the .ufw through JieLi's update service (jlota.js), after the stock firmware's "get ready"
   command. openipixelcolor doesn't need it, and takes 0xC002 for the vendor's own update (firmware/src/app/proto.c),
   which restarts the panel 10 s later, in the middle of this one. The panel keeps its old firmware in the other
   bank until the new one is complete, then restarts. */
async function jlSend(ufw) {
  const prog = $("#fwProg");
  prog.hidden = false; prog.max = ufw.length; prog.value = 0;
  try {
    await jlUpdate({
      server: panel.device.gatt, ufw,
      prepare: panel.custom ? null : () => writePanel(Uint8Array.of(0x04, 0x00, 0x02, 0xc0)),
      progress: (done, total) => { prog.max = total; prog.value = done; emit("install-progress", { done, total }); },
      log: (m) => { console.log(m); log(m); },        /* in the install log too: reports say what the panel did */
    });
  } catch (e) {
    if (e.name === "SecurityError" || e.name === "NotFoundError")
      throw new Error("The page can't reach the panel's update service: disconnect, connect again and pick the panel in the list, then install.");
    if (e instanceof JlUpdateError && panel.custom) await updateNote();
    /* the known problem (issue #1): the panel's flash chip ignores how JieLi's update code erases the start of
       the other half, so the check fails every time; trying again (more slowly, in rescue mode: tried) doesn't help */
    if (panel.custom && /error in the data it received/.test(e.message))
      throw new Error(`${e.message} On some JieLi panels openipixelcolor can't install updates yet: their flash ` +
        "chip ignores how JieLi's update code erases it (issue #1 on GitHub). Trying again won't help; the panel keeps " +
        "running the version it has.");
    throw e;
  }
}

/* openipixelcolor on a JieLi board keeps the update library's own code for an update that failed (health
   reply, exception type 0xD2: firmware-jieli/src/oipc_main.c): into the install log, for reports */
async function updateNote() {
  const h = await rawSend(packet(CMD.DIAG), 4000).catch(() => null);
  if (h && h.length >= 12 && h[7] === 0xd2)
    log(`The panel's code for it: 0x${rd32(h, 8).toString(16).padStart(8, "0")}`);
}

/* Boards whose panel pulls the .ufw piece by piece over the command service (update "pull", the 192 x 32:
   pullota.js). It reads only one flash image's part of the file: progress against that program area. */
async function pullSend(ufw, b) {
  const prog = $("#fwProg"), r = readUfw(ufw, b.key), expect = (r && r.area ? r.area : 0) + 2048;
  prog.hidden = false; prog.max = expect; prog.value = 0;
  await pullUpdate({
    file: ufw, expect, write: (bytes) => writePanel(bytes, true), listen: onNotification,
    progress: (done, total) => { prog.max = total; prog.value = done; emit("install-progress", { done, total }); },
    log: (m) => console.log(m),
  });
}

/* keep the computer awake and warn before closing the page while installing */
let wake = null;
const stay = (e) => { e.preventDefault(); e.returnValue = ""; };
async function guard(onOff) {
  if (onOff) {
    window.addEventListener("beforeunload", stay);
    try { wake = await navigator.wakeLock?.request("screen"); } catch (e) { wake = null; }
  } else {
    window.removeEventListener("beforeunload", stay);
    try { await wake?.release(); } catch (e) { /* already released */ }
    wake = null;
  }
}

/* Install what choose() prepared (the caller has shown the versions and the user said yes): send, wait
   for the restart, connect again, check the version; rounds 2 = once more with the new firmware receiving
   it. Resolves to { ok, error }. */
export async function runInstall(rounds) {
  if (!panel.chWrite || !fw.data || panel.busy) return { ok: false, error: "The panel isn't ready for an install." };
  if (jieliPaused(panelBoard())) return { ok: false, error: "Installing on JieLi panels with their stock firmware is paused (issue #1 on GitHub). Nothing was installed." };
  if (!canInstall()) return { ok: false, error: `This panel isn't supported yet (${panelText(panelInfo())}). Nothing was installed.` };
  if (fw.family != null && panel.family != null && fw.family !== panel.family)
    return { ok: false, error: `This file is for another panel (${familyName(fw.family)}); this one is ${familyName(panel.family)}. Nothing was installed.` };
  const board = panelBoard();
  if (isJieli(board) !== (fw.format === "ufw"))
    return { ok: false, error: `This panel takes ${isJieli(board) ? "a .ufw" : "an .ota.bin"} update file. Nothing was installed.` };
  if (isJieli(board)) {                                /* its product ID, opened with its key, once more */
    const u = readUfw(fw.data, board.key);
    if (!u || u.pid !== board.pid || !u.app || (!board.pid && (!u.tag || u.tag.family !== board.family)))
      return { ok: false, error: "This update file isn't for this panel. Nothing was installed." };
  }
  panel.busy = true; panel.holdDevice = true;
  render();
  await guard(true);
  const data = fw.data, want = fw.version, format = fw.format, st = { heard: false };   /* a file chosen meanwhile waits */
  let sent = false, round = 0;
  try {
    await idle();
    for (round = 1; round <= rounds; round++) {
      resetSteps(round, rounds);
      step("check", "done");
      step("send", "active");
      log(round === 1 ? "Sending…" : "Installing again, with the new firmware receiving it…");
      sent = false; st.heard = false;
      if (format !== "ufw") await otaSend(data, st);
      else if (board.update === "pull") await pullSend(data, board);
      else await jlSend(data);
      sent = true;
      step("send", "done"); step("restart", "active");
      log("Sent. The panel is installing and restarting…");
      const { v, health } = await reconnect();
      step("restart", "done"); step("verify", "active");
      const got = fwVersionOf(v).text;
      if (want && got !== want) throw new Error(`The panel came back with ${got}, not ${want}: the update didn't install.`);
      if (health && health[5] !== 0) throw new Error(`The panel came back in rescue mode (${healthText(health)}). Install a working firmware.`);
      step("verify", "done");
      log(`Back, running ${got}${fwVersionOf(v).custom ? "" : " (stock firmware)"}.`);
    }
    log(rounds === 2 ? `Done. ${want} is installed and can update itself.` : "Done.");
    panel.busy = false; panel.holdDevice = false;
    refreshStatus();
    emit("connected", { custom: panel.custom, level: panel.level, rescue: panel.rescue, version: panel.version });
    return { ok: true };
  } catch (e) {
    const restarts = st.heard ? "; the panel restarts in 10 s" : "";
    const msg = sent ? e.message : round > 1 ? `${e.message} ${want} is installed, but it couldn't install itself a second time${restarts}.`
      : `${e.message} Nothing was installed${restarts}.`;
    const active = $("#fwSteps li[data-state='active']");
    if (active) active.dataset.state = "error";
    log(msg, true);
    panel.busy = false; panel.holdDevice = false;
    if (!panel.chWrite) disconnect();
    else emit("connected", { custom: panel.custom, level: panel.level, rescue: panel.rescue, version: panel.version });
    return { ok: false, error: msg };
  } finally {
    await guard(false);
    $("#fwProg").hidden = true;
    render();
  }
}

/* ---- the card: what the panel runs, what's newest, one button for what to do ---- */
let armed = 0;
function disarm() { clearTimeout(armed); armed = 0; $("#fwConfirm").textContent = ""; render(); }
function render() {
  const on = !!panel.chWrite, btn = $("#fwInstall");
  $("#fwConnect").hidden = on;
  $("#fwOnPanel").textContent = !on ? "–" : panel.custom ? `openipixelcolor ${panel.version}${panel.rescue ? " (rescue mode)" : ""}` : `Stock firmware ${panel.version}`;
  $("#fwLatest").textContent = latest ? `openipixelcolor ${latest.version}` : "–";
  $("#fwLatestDate").textContent = latest ? new Date(latest.date).toLocaleDateString() : "";
  $("#fwNotes").hidden = !latest || !latest.release;
  if (latest && latest.release) $("#fwNotes").href = latest.release;
  $("#fwSelfTest").disabled = panel.busy || !on || !panel.custom || isJieli(panelBoard());   /* 0xC000: not on JieLi */

  let status, label = "", primary = true;
  if (!on) status = "Connect a panel to check its firmware.";
  else if (panel.busy) status = "Installing. Keep the panel on and nearby.";
  else if (!canInstall()) {
    const check = idsToCheck();
    status = check ? "Check which model this panel is."
      : jieliPaused(panelBoard()) ? "Installing on this panel is paused." : "This panel isn't supported yet.";
    $("#fwWhy").textContent = check ? "Check the model" : "Details";
  }
  else if (fw.source === "file" && fw.data && fw.family != null && panel.family != null && fw.family !== panel.family)
    status = `This file is for another panel (${familyName(fw.family)}); this one is ${familyName(panel.family)}.`;
  else if (fw.source === "file" && fw.data && isJieli(panelBoard()) !== (fw.format === "ufw"))
    status = `This panel takes ${isJieli(panelBoard()) ? "a .ufw" : "an .ota.bin"} update file.`;
  else if (fw.source === "file") {
    status = fw.data ? `Ready: ${fw.name}.` : "This file can't be installed.";
    label = fw.data ? `Install ${fw.version ? `openipixelcolor ${fw.version}` : "this file"}` : "";
  } else if (!latest) status = "No release found. You can still install a file.";
  else if (!panelBoard() || !(panelBoard().file || panelBoard().family === 3)) status = "The latest release has no file for this panel.";
  else if (!panel.custom) {
    status = panelBoard().tested ? "Stock firmware." : "Stock firmware. The build for this panel hasn't been tested yet.";
    label = `Install openipixelcolor ${latest.version}`;
  }
  else if (panel.rescue) {                             /* a working firmware again is what it needs */
    status = "The panel is in rescue mode. Install the firmware again to start it normally.";
    label = newerVersion(latest.version, panel.version) ? `Update to ${latest.version}`
      : newerVersion(panel.version, latest.version) ? `Install ${latest.version}` : `Reinstall ${latest.version}`;
  }
  else if (newerVersion(latest.version, panel.version)) { status = `Update available: ${latest.version}.`; label = `Update to ${latest.version}`; }
  else if (newerVersion(panel.version, latest.version)) { status = "Newer than the latest release."; label = `Install ${latest.version}`; primary = false; }
  else { status = "Up to date."; label = `Reinstall ${latest.version}`; primary = false; }
  $("#fwStatus").textContent = status;
  $("#fwStatus").classList.toggle("ok", on && status === "Up to date.");
  const unsupported = on && !panel.busy && !canInstall();
  $("#fwStatus").classList.toggle("bad", unsupported && !idsToCheck());   /* a model to check isn't an error */
  $("#fwWhy").hidden = !unsupported;
  btn.hidden = !on || !label;
  btn.disabled = panel.busy;
  btn.textContent = armed ? "Click again to install" : label;
  btn.classList.toggle("primary", primary || !!armed);
}
async function onInstall() {
  if (!panel.chWrite || panel.busy || !canInstall()) return;
  if (!armed) {
    if (fw.source === "release") {                     /* the release is fetched when it's needed */
      try { if (!latest || !(await chooseRelease())) throw new Error("The release download didn't check out. Reload and try again."); }
      catch (e) { log(e.message, true); return; }
    }
    if (!fw.data) return;
    const v = await send(CMD.VERSION).catch(() => null);
    if (!v) { log("The panel didn't answer. Nothing was installed.", true); return; }
    const risky = untestedTarget();
    if (risky) {                                       /* the warning is the confirmation */
      if (!(await riskConfirm(risky, null, fw.version != null))) return;
    } else {
      const now = fwVersionOf(v);
      $("#fwConfirm").textContent = `${now.custom ? now.text : `Stock ${now.text}`} → ${fw.version || "this file"}. Keep the panel on and nearby.`;
      armed = setTimeout(disarm, 8000);
      render();
      return;
    }
  }
  disarm();
  const r = await runInstall(fw.version && $("#fwTwice").checked ? 2 : 1);
  if (r.ok) toast(fw.version ? `Installed ${fw.version}.` : "Installed.", { kind: "ok" });
  else toastError(r.error);
}

async function selfTest() {
  if (!panel.chWrite || !panel.custom || panel.busy || isJieli(panelBoard())) return;
  panel.busy = true; render();
  try {
    await idle();
    const data = new Uint8Array(OTA_CHUNK).map((_, i) => (i * 37 + 11) & 255), good = crc32(data);
    await frame(CMD.OTA_BEGIN, [1, ...u32(~good >>> 0), ...u32(data.length)], [5, 0, 0, 0xC0, 1], 10000);
    const t0 = performance.now();
    const r = await frame(CMD.OTA_CHUNK, [0, ...u32(good), ...u32(data.length), ...data], null, 30000);
    const s = ((performance.now() - t0) / 1000).toFixed(1);
    if (sameBytes([...r.slice(0, 5)], [5, 0, 1, 0xC0, 0])) log("Flash check passed. The panel restarts in 10 s.");
    else log(`Flash check failed (unexpected answer after ${s} s). Don't install firmware on this panel.`, true);
  } catch (e) { log(e.message + " Don't install firmware until the flash check passes.", true); }
  panel.busy = false; render();
}

/* ---- update notice, in the dialog over the page: after connecting, when the panel runs an older
   openipixelcolor than the release. Update now goes to Device, where the install shows its steps. Panels
   with the stock firmware get a hint only (a toast), and only when they look like this board (canInstall);
   other panels get the "not supported" dialog. ---- */
let notice = null, later = false, vendorHinted = false;
async function updateFromNotice(want) {
  emit("navigate", "device");
  requestAnimationFrame(() => $(".card.fw").scrollIntoView({ block: "start", behavior: "smooth" }));
  let ok = false;
  try { ok = await chooseRelease(); } catch (e) { /* below */ }
  if (!ok) {
    const msg = "Couldn't download the update. Nothing was installed. Reload the page and try again.";
    log(msg, true); toastError(msg);
    return;
  }
  const risky = untestedTarget();
  if (risky && !(await riskConfirm(risky))) { log("Not installed."); return; }
  const r = await runInstall(1);
  if (r.ok) toast(`Updated to ${want}.`, { kind: "ok" });
  else toastError(r.error);
}
/* the update dialog; onUpdate / onSkip run as it closes, then onClose(how): "update", "skip" or "close" */
function updateDialog({ have, want, release, onUpdate, onSkip, onClose }) {
  let how = "close";
  const d = dialog({
    tone: "info",
    icon: "update",
    title: `openipixelcolor ${want} is ready`,
    text: "The update takes about a minute and the panel restarts by itself. Keep it on and nearby until it's done.",
    body: [
      dlgFacts([["On the panel", have], ["Latest release", want]]),
      release ? el("p", { class: "dlg-note" }, el("a", { href: release, target: "_blank", rel: "noopener" }, `What's new in ${want}`)) : null,
    ],
    actions: [
      dlgButton("Later", () => d.close()),
      dlgButton("Update now", () => { if (panel.busy) return; how = "update"; d.close(); onUpdate(); }, { primary: true }),
    ],
    after: dlgButton("Skip this version", () => { how = "skip"; d.close(); onSkip(); }, { quiet: true }),
    onClose: () => { if (onClose) onClose(how); },
  });
  return d;
}
const stockHint = (version) => toast(`openipixelcolor ${version} can be installed under Device.`,
  { title: "This panel runs the stock firmware", timeout: 12000, action: { label: "Open Device", fn: () => emit("navigate", "device") } });
function showUpdate() {
  if (!latest || !panel.chWrite || panel.busy || notice) return;
  const b = panelBoard();
  if (!b || !(b.file || b.family === 3)) return;     /* nothing in this release for this panel */
  if (!panel.custom) {
    if (vendorHinted || !canInstall() || !b.tested) return;   /* untested boards: only under Device */
    stockHint(latest.version);
    vendorHinted = true;
    return;
  }
  if (!newerVersion(latest.version, panel.version) || later || store.get("skipUpdate", "") === latest.version) return;
  const want = latest.version;
  notice = updateDialog({
    have: panel.version, want, release: latest.release,
    onUpdate: () => updateFromNotice(want),
    onSkip: () => { store.set("skipUpdate", want); toast(`Skipped ${want}. You can still install it under Device.`); },
    onClose: (how) => { if (how !== "update") later = true; notice = null; },
  });
}

/* the release list: firmware/latest.json next to the hosted page */
async function loadLatest() {
  const r = await fetch(RELEASES + "latest.json", { cache: "no-store" });
  const j = r.ok ? await r.json() : null;
  if (!j || !j.file || !versionLevel(String(j.version))) return latest;
  latest = Object.assign(j, { version: String(j.version) });
  render();
  emit("release", latest);
  return latest;
}

/* ---- for the debug menu (debug.js): the dialogs and notices as previews, with sample data when the
   connected panel doesn't show them; previews never install anything ---- */
const SAMPLE_PANEL = { size: "48 × 24", model: "0x89", firmware: "23.11", bt: "1.05" };
export const fwDebug = {
  canInstall,
  panelInfo,
  panelBoard,
  checkRelease: loadLatest,
  /* the warning before installing on an untested panel: the connected panel's board, or a 64 x 64 sample */
  previewRisk(onClose) {
    const b = panelBoard();
    riskConfirm(b && !b.tested ? b : { family: 5, panel: "64x64", tested: false }, onClose)
      .then((yes) => { if (yes) toast("Preview only: nothing was installed."); });
  },
  previewUpdate(onClose) {
    const want = latest ? latest.version : "106";
    const have = panel.custom && newerVersion(want, panel.version) ? panel.version : String(Math.max(100, Number(want) - 1));
    updateDialog({
      have, want, release: latest && latest.release,
      onUpdate: () => toast("Preview only: nothing was installed."),
      onSkip: () => toast("Preview only: the version wasn't skipped."),
      onClose,
    });
  },
  previewNotSupported(onClose) {
    notSupportedDialog(panel.chWrite && !canInstall() ? panelInfo() : SAMPLE_PANEL, onClose);
  },
  previewPaused(onClose) { pausedDialog(boardFor(18), onClose); },
  previewStockHint() { stockHint(latest ? latest.version : "106"); },
  /* Later, Skip this version, the stock firmware hint and the "not supported" dialog show again */
  resetNotices() {
    later = false; vendorHinted = false; nopeShown = false; store.del("skipUpdate");
    if (lastDeviceId) store.del(`ids.${lastDeviceId}`);   /* the model check of the last panel, too */
    panel.ids = null;
  },
  /* installing on boards that aren't released (boards.json release false): this page only, off at every load;
     each install still asks with the untested-board warning */
  allowUnreleased(onOff) { unreleased = !!onOff; disarm(); },
  unreleasedAllowed: () => unreleased,
  /* the model check, for the first board that needs one */
  previewCheckIds(onClose) { checkIdsDialog(boards().find((b) => b.ids), onClose, true); },
};

export function initFirmware() {
  const drop = $("#fwDrop");
  const take = async (f) => { if (f) choose(new Uint8Array(await f.arrayBuffer()), f.name); };
  $("#fwFile").addEventListener("change", (e) => { take(e.target.files[0]); e.target.value = ""; });
  drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
  drop.addEventListener("dragleave", () => drop.classList.remove("over"));
  drop.addEventListener("drop", (e) => { e.preventDefault(); drop.classList.remove("over"); take(e.dataTransfer.files[0]); });
  $("#fwBack").addEventListener("click", backToRelease);
  $("#fwLocal").addEventListener("click", async () => {
    try {
      const r = await fetch(localBuild(), { cache: "no-store" });
      if (!r.ok) throw new Error("The build isn't there any more. Build the firmware first.");
      choose(new Uint8Array(await r.arrayBuffer()), "the build on this computer");
    } catch (e) { log(e.message, true); }
  });
  $("#fwInstall").addEventListener("click", onInstall);
  $("#fwWhy").addEventListener("click", showNotSupported);
  $("#fwSelfTest").addEventListener("click", selfTest);
  $("#fwConnect").addEventListener("click", () => connect());
  $("#fwConnect").disabled = !supported;

  if (onThisComputer) {
    const notes = [];
    const jieli = boards().filter(isJieli).map((b) => [localJieli(b), `firmware-jieli/build (${b.panel})`]);
    for (const [url, what] of [[LOCAL_BUILD, "firmware/build/fw.ota.bin"], ...jieli]) {
      fetch(url, { method: "HEAD", cache: "no-store" }).then((r) => {
        if (!r.ok) return;
        const t = r.headers.get("Last-Modified");
        notes.push(t ? `${what}, built ${new Date(t).toLocaleString()}` : what);
        $("#fwLocalNote").textContent = notes.join("; ");
        $("#fwLocalRow").hidden = false;
        $("#fwOther").open = true;                     /* working on the firmware: show it */
      }).catch(() => { /* not served by serve.py */ });
    }
  }
  /* which boards have a build comes with the release list: decide about a panel once it's loaded (or failed) */
  const ready = loadLatest().catch(() => null);         /* offline, or no release published yet */
  ready.then((l) => { if (l) showUpdate(); });

  on("connected", () => {
    if (panel.device) {
      /* a file chosen for another panel isn't offered to this one (another firmware tells no board) */
      if (lastDeviceId && panel.device.id !== lastDeviceId && fw.source === "file" && !panel.busy) backToRelease();
      lastDeviceId = panel.device.id;
    }
    render();
    ready.then(() => {
      render();
      if (!panel.chWrite || panel.busy) return;
      if (!canInstall()) { if (!nopeShown) showNotSupported(); }
      else showUpdate();
    });
  });
  on("disconnected", () => { nopeShown = false; if (!panel.busy) disarm(); else render(); });
  on("state", render);
  render();
}
