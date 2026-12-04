#!/usr/bin/env python3
"""Offline experimental UFW candidate generator. Never connects to a panel.

Tune CRCs using explicitly reserved, linker-proven app padding. Never edit
executable instructions or copy stock code. This models only the known
unaligned prefix and fixed boot-record fields, not a complete recovery.
"""
import argparse
from binascii import crc_hqx
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ota_recovery_check import area, assess, header, layout
from ufw_check import Bad, check, need
from ufw_pack import enc, load_board, sfc

VARIANTS = ("flash.bin", "flash2.bin", "flash3.bin", "flash4.bin")


def crc(data):
    return crc_hqx(data, 0)


def set_crc(buf, pos, value):
    struct.pack_into("<H", buf, pos, value)


def entries(ufw):
    h = enc(ufw[:64], 0xffff)
    count = struct.unpack_from("<H", h, 8)[0]
    need(64 + count * 80 <= len(ufw), "invalid UFW entry table")
    found = {}
    for i in range(count):
        at = 64 + i * 80
        e = bytearray(enc(ufw[at:at + 80], 0xffff))
        name = e[64:].split(b"\0")[0].decode("latin1")
        off, size = struct.unpack_from("<II", e, 8)
        need(off >= 64 + count * 80 and off + size <= len(ufw), "invalid UFW entry bounds")
        need(name not in found, "duplicate UFW entry")
        found[name] = (at, e, off, size)
    return found


class Flash:
    def __init__(self, image, key):
        self.image = image
        self.base = layout(image)[2][0]
        self.info, self.cipher = area(image, self.base)
        self.plain = sfc(self.cipher, self.base, self.base, key)
        self.stream = bytes(a ^ b for a, b in zip(self.plain, self.cipher))
        app = []
        for at in range(32, 0x120, 32):
            e = self.plain[at:at + 32]
            if e[16:24] == b"app.bin\0":
                off, length = struct.unpack_from("<II", e, 4)
                app.append((at, off, length))
        need(len(app) == 1, "expected one app entry")
        self.entry, self.off, self.length = app[0]
        need(self.off >= 0x120 and self.off + self.length <= len(self.plain), "bad app bounds")

    def patched_plain(self, app):
        need(len(app) == self.length, "app length must remain fixed")
        p = bytearray(self.plain)
        p[self.off:self.off + self.length] = app
        set_crc(p, self.entry + 2, crc(app))
        set_crc(p, self.entry, crc(p[self.entry + 2:self.entry + 32]))
        set_crc(p, 2, crc(p[32:]))
        set_crc(p, 0, crc(p[2:32]))
        return p

    def fields(self, p):
        pcrc = crc(p)
        # CRC with initial zero is linear over XOR; same SFC keystream.
        return pcrc, pcrc ^ crc(self.stream)

    def constrained_bytes(self, app, prefix, next_counter):
        p = self.patched_plain(app)
        pcrc, scrc = self.fields(p)
        payload = bytes(a ^ b for a, b in zip(p[:prefix], self.stream))
        boot = enc(struct.pack("<HHHHI", 0, pcrc, scrc, next_counter, len(p)), 0xffff)[2:]
        return payload + boot

    def rebuild(self, app):
        p = self.patched_plain(app)
        encrypted = bytes(a ^ b for a, b in zip(p, self.stream))
        info = bytearray(self.info)
        struct.pack_into("<HH", info, 2, crc(p), crc(encrypted))
        set_crc(info, 0, crc(info[2:]))
        image = bytearray(self.image)
        image[self.base - 32:self.base] = enc(info, 0xffff)
        image[self.base:self.base + len(encrypted)] = encrypted
        return bytes(image)


def solve(columns, target):
    """GF(2) column elimination: return bitset of variables, or None."""
    pivots = {}
    for i, value in enumerate(columns):
        mask = 1 << i
        while value:
            bit = value.bit_length() - 1
            if bit not in pivots:
                pivots[bit] = (value, mask)
                break
            v, m = pivots[bit]
            value ^= v
            mask ^= m
    result = 0
    while target:
        bit = target.bit_length() - 1
        if bit not in pivots:
            return None, len(pivots)
        v, m = pivots[bit]
        target ^= v
        result ^= m
    return result, len(pivots)


def repack(ufw, table, flashes, app):
    out = bytearray(ufw)
    for name, flash in flashes.items():
        at, e, off, size = table[name]
        image = flash.rebuild(app)
        need(len(image) == size, "image length changed")
        out[off:off + size] = image
        e = bytearray(e)
        set_crc(e, 4, crc(image))
        out[at:at + 80] = enc(e, 0xffff)
    h = bytearray(enc(out[:64], 0xffff))
    count = struct.unpack_from("<H", h, 8)[0]
    set_crc(h, 2, crc(out[64:64 + count * 80]))
    set_crc(h, 0, crc(h[2:]))
    out[:64] = enc(h, 0xffff)
    return bytes(out)


MARKER = b"OIPC-CRC-PAD-V1:"
PAD_BYTES = 32
END_MARKER = MARKER[::-1]


def padding_manifest(app, ufw, board_name):
    block = MARKER + b"\xff" * PAD_BYTES + END_MARKER
    at = app.find(block)
    need(at >= 0 and app.find(block, at + 1) < 0, "missing or ambiguous reserved padding marker")
    # Both markers must survive the compiled image; only the middle bytes may change.
    return {"schema": 1, "board": board_name, "template_sha256": hashlib.sha256(ufw).hexdigest(),
            "app_sha256": hashlib.sha256(app).hexdigest(), "padding": [[at + len(MARKER), PAD_BYTES]]}


def read_manifest(board, template, manifest):
    app, _ = check(board, template)
    expected = padding_manifest(app, template, manifest.get("board"))
    need(manifest == expected, "padding manifest does not match template or marker")
    return [tuple(p) for p in expected["padding"]]


def generate(board, template, raw, variant, active_bank, padding):
    """Return report and optional candidate. Exact raw snapshot required."""
    app, _ = check(board, template)
    need(len(raw) == 0x100000, "exact raw 1 MiB snapshot required")
    table = entries(template)
    flashes = {}
    for name in VARIANTS:
        _, e, off, size = table[name]
        need(struct.unpack_from("<I", e, 24)[0] == 0, "unexpected encrypted flash container")
        flashes[name] = Flash(template[off:off + size], board["key"])
    f = flashes[variant]
    r = assess(f.image, raw, active_bank, exact_dump=True)
    report = {"variant": variant, "active_bank": active_bank, "target_boot_record": hex(r["target"]),
              "next_sector": hex(r["boundary"]), "template_sha256": hashlib.sha256(template).hexdigest(),
              "snapshot_sha256": hashlib.sha256(raw).hexdigest(),
              "initial_payload_conflicts": len(r["payload_conflicts"]),
              "initial_boot_conflicts": len(r["boot_conflicts"]),
              "counter_conflicts": len(r["counter_conflicts"]),
              "limitations": ["Models the first partial sector and fixed boot fields only.",
                              "Legacy boot-record CRC/reserved bytes are not predictable.",
                              "No claim of executable compatibility or successful installation."]}
    if r["counter_conflicts"]:
        return {**report, "status": "blocked-boot-counter"}, None
    if r["target"] == r["boundary"]:
        return {**report, "status": "aligned-no-special-candidate-needed"}, None
    target = r["target"] + 32
    prefix = max(0, min(r["boundary"] - target, len(f.plain)))
    old = raw[target:target + prefix] + raw[r["target"] + 2:r["target"] + 12]
    forbidden = int.from_bytes(bytes(x ^ 255 for x in old), "little")
    active_info, _ = area(raw, layout(raw)[2][active_bank - 1])
    counter = (struct.unpack_from("<H", active_info, 6)[0] + 1) & 0xffff

    positions = []
    for off, length in padding:
        need(length > 0 and 0 <= off < off + length <= len(app), "padding outside app")
        need(all(flash.off + off >= prefix for flash in flashes.values()),
             "padding overlaps constrained prefix")
        need(all(x == 255 for x in app[off:off + length]), "padding must be reserved 0xff bytes")
        positions.extend(range(off, off + length))
    need(len(set(positions)) == len(positions) <= 32, "padding overlaps or exceeds 32 bytes")
    report["padding_bytes"] = len(positions)

    def vector(a):
        return int.from_bytes(f.constrained_bytes(a, prefix, counter), "little") & forbidden

    initial = vector(app)
    columns = []
    trial = bytearray(app)
    for pos in positions:
        for bit in range(8):
            trial[pos] ^= 1 << bit
            columns.append(vector(trial) ^ initial)
            trial[pos] ^= 1 << bit
    solution, rank = solve(columns, initial)
    report["solver_rank"] = rank
    if solution is None:
        # A different linked app may be necessary. Never overwrite executable bytes.
        return {**report, "status": "blocked-fixed-prefix-or-crc"}, None
    for i in range(len(columns)):
        if solution >> i & 1:
            trial[positions[i // 8]] ^= 1 << (i % 8)
    need(vector(trial) == 0, "internal constraint solver failure")
    candidate = repack(template, table, flashes, trial)
    got, _ = check(board, candidate)
    need(got == trial, "repacked app mismatch")
    final = assess(flashes[variant].rebuild(trial), raw, active_bank, exact_dump=True)
    need(not any(final[k] for k in ("payload_conflicts", "boot_conflicts", "counter_conflicts")),
         "repacked image does not meet physical constraints")
    report.update(status="candidate-not-disproven", modified_app_bytes=sum(a != b for a, b in zip(app, trial)),
                  candidate_sha256=hashlib.sha256(candidate).hexdigest())
    return report, candidate


def parse_padding(value):
    try:
        off, length = value.split(":")
        return int(off, 0), int(length, 0)
    except ValueError as e:
        raise argparse.ArgumentTypeError("expected APP_OFFSET:LENGTH") from e


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("board", type=Path)
    p.add_argument("template", type=Path, help="valid UFW containing the corrected updater")
    p.add_argument("--raw-dump", type=Path, required=True, help="exact physical raw 1 MiB snapshot")
    p.add_argument("--variant", required=True, choices=VARIANTS)
    p.add_argument("--active-bank", required=True, type=int, choices=(1, 2))
    p.add_argument("--padding", action="append", type=parse_padding, default=[],
                   help="linker-proven unused 0xff app bytes, OFFSET:LENGTH; max 32 bytes total")
    p.add_argument("--padding-manifest", type=Path,
                   help="use the hash-bound reserved padding manifest from build.py")
    p.add_argument("--out", type=Path, help="optional offline candidate, must end in .candidate.ufw")
    a = p.parse_args()
    try:
        if a.out:
            need(a.out.name.endswith(".candidate.ufw"), "output must end in .candidate.ufw")
            need(not a.out.exists(), "refusing to overwrite existing file")
        board, template = load_board(a.board), a.template.read_bytes()
        need(not (a.padding and a.padding_manifest), "choose explicit padding or a manifest, not both")
        padding = (read_manifest(board, template, json.loads(a.padding_manifest.read_text()))
                   if a.padding_manifest else a.padding)
        report, candidate = generate(board, template, a.raw_dump.read_bytes(),
                                     a.variant, a.active_bank, padding)
        if a.out and candidate is not None:
            with a.out.open("xb") as f:
                f.write(candidate)
            report["output"] = str(a.out)
        print(json.dumps(report, indent=2))
        return 0 if candidate is not None else 2
    except (Bad, OSError, ValueError, KeyError, struct.error) as e:
        p.error(str(e))


if __name__ == "__main__":
    sys.exit(main())
