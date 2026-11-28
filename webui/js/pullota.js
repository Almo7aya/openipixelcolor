// The update of the 192 x 32 panel (firmware family 29, boards.json "update": "pull"): its Bluetooth is a
// separate chip, and the panel pulls the update file (.ufw) piece by piece through it. The stock firmware and
// openipixelcolor's build for that board do the same. Written from how the protocol behaves
// (docs/OTHER-PANELS.md); tested against a simulated panel (tools/ci/pullota_test.mjs).
//
//  On the panel's own command service (the page writes FA02, the panel notifies on FA03):
//  1. The page writes 05 00 AA 55 02. The panel echoes it and hands the link to its update code.
//  2. The panel asks for a piece: 0C 00 A5 5A | offset (u32 LE) | length (u32 LE), 12 bytes, in any order.
//  3. The page answers: length + 12 (u16 LE) | A5 5A | the request's 8 bytes | that many bytes of the file from
//     the offset, in writes of at most 509 bytes, each finished before the next, about 30 ms apart.
//  4. 05 00 AA 55 01: the panel has it and restarts into it by itself; any other last byte: it failed. Some
//     failures send nothing, and the panel asks for a piece up to 4 times about 5 s apart: the page gives up
//     after 25 s without a request. After a failure the panel waits in its update mode until it's switched
//     off and on; its old firmware stays.

export class PullUpdateError extends Error {}

const START = Uint8Array.of(0x05, 0x00, 0xaa, 0x55, 0x02);
const AGAIN = " Switch the panel off and on before trying again.";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const le32 = (p, o) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
const isRequest = (v) => v.length === 12 && v[0] === 0x0c && v[1] === 0 && v[2] === 0xa5 && v[3] === 0x5a;
const isStatus = (v) => v.length >= 5 && v[0] === 0x05 && v[1] === 0 && v[2] === 0xaa && v[3] === 0x55;

/**
 * Update a panel that pulls its update file.
 *   file      the update file (Uint8Array), already checked for this board (product ID, key)
 *   write     async (bytes) => {}: one write to FA02, resolved when it has completed
 *   listen    (fn) => unlisten: fn(bytes) for every notification on FA03
 *   expect    about how many bytes the panel will ask for (for progress; it reads only part of the file)
 *   progress  (done, total) => {}
 *   log       (text) => {}
 *   piece, gap, quietMs: the largest write (at most 509), the pause before each write, how long a silent
 *             panel is waited for
 * Resolves when the panel reports success (it then restarts by itself); throws PullUpdateError with a
 * sentence for people.
 */
export function pullUpdate({ file, write, listen, expect = 0, progress, log, piece = 244, gap = 30, quietMs = 25000 }) {
  if (!(piece > 0 && piece <= 509)) throw new RangeError("piece: 1-509 bytes");
  return new Promise((resolve, reject) => {
    let done = false, started = false, served = false, asked = false, timer = 0, queue = Promise.resolve(), current = null, got = 0;
    const seen = new Set();
    let unlisten = null;
    const finish = (err) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      if (unlisten) unlisten();
      if (err) reject(err instanceof PullUpdateError ? err : new PullUpdateError(`${err.message || err}${started ? AGAIN : ""}`));
      else resolve();
    };
    const arm = () => {
      clearTimeout(timer);
      timer = setTimeout(() => finish(new PullUpdateError((asked ? "The panel stopped asking for the file."
        : "The panel didn't start its update.") + AGAIN)), quietMs);
    };
    /* one request, answered in full (writes in order, never two at once) */
    const answer = async (req) => {
      const at = le32(req, 4), n = le32(req, 8);
      if (!n || n + 12 > 0xffff || at + n > file.length) throw new PullUpdateError("The panel asked for a piece the file doesn't have." + AGAIN);
      const frame = new Uint8Array(12 + n);
      frame.set([(n + 12) & 255, (n + 12) >> 8, 0xa5, 0x5a]);
      frame.set(req.subarray(4, 12), 4);
      frame.set(file.subarray(at, at + n), 12);
      for (let o = 0; o < frame.length; o += piece) {
        await sleep(gap);
        if (done) return;
        await write(frame.subarray(o, o + piece));
      }
      served = true;
      if (!seen.has(at)) { seen.add(at); got += n; }
      progress?.(got, Math.max(expect, got));
      arm();
    };
    unlisten = listen((v) => {
      if (done) return;
      if (isRequest(v)) {
        const req = v.slice(0, 12), key = req.join(" ");
        if (key === current) return;                    /* the same notification twice */
        current = key;
        asked = true;
        arm();
        queue = queue.then(() => answer(req)).then(() => { if (current === key) current = null; }).catch(finish);
      } else if (isStatus(v)) {
        if (!served && v[4] === 2) return;              /* the echo of the start */
        if (served && v[4] === 1) { log?.("Pull update: the panel has it"); finish(); return; }
        finish(new PullUpdateError(`The update failed on the panel (status ${v[4]}).${AGAIN}`));
      }
    });
    arm();
    log?.("Pull update: start");
    write(START).then(() => { started = true; }, finish);   /* a failed start leaves the panel as it was */
  });
}
