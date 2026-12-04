// Deliberately no generic write interface: the lab only calls known information queries.
import { jlProbe } from "./jlota.js";
import { CMD, packet } from "./protocol.js";
const base = (n) => "0000" + n.toString(16).padStart(4, "0") + "-0000-1000-8000-00805f9b34fb";
const hex = (b) => Array.from(b, x => x.toString(16).padStart(2, "0")).join("");
const text = document.getElementById("report"), btn = document.getElementById("probe"), copy = document.getElementById("copy");
const error = (e) => e.name || "Error"; // do not record device identifiers in exception strings
async function appProbe(server) {
  const svc = await server.getPrimaryService(base(0xfa00));
  const wr = await svc.getCharacteristic(base(0xfa02)), nt = await svc.getCharacteristic(base(0xfa03));
  const result = {};
  await nt.startNotifications();
  try {
    for (const [name, cmd] of [["version", CMD.VERSION], ["health", CMD.DIAG], ["panel_info", CMD.PANEL_INFO]]) {
      let listener, timer;
      try {
        const response = new Promise(resolve => {
          listener = e => {
            const v = e.target.value, b = new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
            if (b.length >= 4 && b[2] === (cmd & 255) && b[3] === (cmd >> 8)) resolve(b.slice());
          };
          nt.addEventListener("characteristicvaluechanged", listener);
          timer = setTimeout(() => resolve(null), 2500);
        });
        if (wr.properties.write) await wr.writeValueWithResponse(packet(cmd));
        else await wr.writeValueWithoutResponse(packet(cmd));
        const b = await response;
        result[name] = b ? hex(b) : null;
        if (name === "health" && b?.length >= 12 && b[7] === 0xd2)
          result.ota_failure = {alignment_bytes: b[11] * 256, sdk_error: b[10], active_base_4k: b[9], vm_start_byte: b[8]};
      } finally {
        clearTimeout(timer);
        if (listener) nt.removeEventListener("characteristicvaluechanged", listener);
      }
    }
  } finally { await nt.stopNotifications().catch(() => {}); }
  return result;
}
btn.onclick = async () => {
  btn.disabled = true; copy.disabled = true;
  const report = {schema: 1, services: [], app: null, rcsp: null};
  let device;
  try {
    if (!navigator.bluetooth) throw new Error("Web Bluetooth unavailable; use Chrome/Edge over HTTPS");
    device = await navigator.bluetooth.requestDevice({acceptAllDevices: true, optionalServices: [base(0xfa00), base(0xae00)]});
    const server = await device.gatt.connect();
    for (const svc of await server.getPrimaryServices()) {
      const chars = await svc.getCharacteristics().catch(() => []);
      report.services.push({uuid: svc.uuid, characteristics: chars.map(c => ({uuid: c.uuid,
        read: c.properties.read, write: c.properties.write, writeWithoutResponse: c.properties.writeWithoutResponse, notify: c.properties.notify}))});
    }
    try { report.app = await appProbe(server); } catch (e) { report.app = {error: error(e)}; }
    try { report.rcsp = await jlProbe({server}); } catch (e) { report.rcsp = {error: error(e)}; }
  } catch (e) { report.error = navigator.bluetooth ? error(e) : "Web Bluetooth unavailable"; }
  finally {
    if (device?.gatt.connected) device.gatt.disconnect();
    text.textContent = JSON.stringify(report, null, 2);
    copy.disabled = false; btn.disabled = false;
  }
};
copy.onclick = async () => { await navigator.clipboard.writeText(text.textContent); };
