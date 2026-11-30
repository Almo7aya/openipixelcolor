// The Device destination (the firmware install itself is firmware.js): rotation, panel details, and the
// factory reset, which needs the button held down for a moment.
import { $, $$, on, holdToConfirm } from "../core.js?v=d1c7ae4";
import { CMD } from "../protocol.js?v=d1c7ae4";
import { panel, send, act, healthOf } from "../ble.js?v=d1c7ae4";
import { toast, toastError } from "../toast.js?v=d1c7ae4";
import { size, sizeText } from "../size.js?v=d1c7ae4";
import { connectedBoard } from "../firmware.js?v=d1c7ae4";

function details() {
  const on = !!panel.chWrite;
  $("#dvFw").textContent = on ? panel.versionFull : "–";
  /* a 64 x 64 panel on openipixelcolor draws at 32 x 32, shown at twice the size */
  const drawn = panel.custom && (panel.panelW !== size.w || panel.panelH !== size.h);
  const matrix = drawn ? `${panel.panelW} × ${panel.panelH}, drawn at ${sizeText()}`
    : `${sizeText()}${size.known ? "" : " (model not recognised: assumed)"}`;
  $("#dvSize").textContent = on ? `${matrix}${panel.type != null ? `, type 0x${panel.type.toString(16).padStart(2, "0")}` : ""}` +
    `${connectedBoard() ? `, ${connectedBoard().chip === "jieli" ? "JieLi" : "MVSilicon"} chip` : ""}` : "–";
  $("#dvBt").textContent = on ? panel.btVersion : "–";
  $("#dvState").textContent = on ? healthOf() : "–";
  if (!on) $("#dvSaved").textContent = "–";
  else if (panel.custom && panel.level < 12) $("#dvSaved").textContent = "Not kept (needs newer firmware)";
  $$("#rotate .btn").forEach((b) => { b.disabled = !on; });
  $("#resetHold").disabled = !on;
}

export function initDeviceView() {
  $$("#rotate .btn").forEach((b) => b.addEventListener("click", () => act(() => send(CMD.ORIENT, [Number(b.dataset.orient)]))));
  holdToConfirm($("#resetHold"), () => {
    if (panel.custom && panel.level < 12) { toastError("Resetting needs newer firmware on the panel. Install it above."); return; }
    act(async () => { await send(CMD.FACTORY, [0xA5]); toast("Back to factory settings. They're saved in a few seconds.", { kind: "ok" }); });
  });
  on("state", details);
  on("connected", details);
  on("status", (r) => { if (r.length >= 14) $$("#rotate .btn").forEach((b) => b.setAttribute("aria-pressed", String(Number(b.dataset.orient) === r[13]))); });
  on("saved", (text) => { $("#dvSaved").textContent = text; });
  details();
}
