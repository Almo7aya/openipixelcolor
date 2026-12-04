#!/usr/bin/env python3
"""Offline necessary-condition check for recovery through the OLD AC63 updater.

No Bluetooth or flash writes. On a 4 KiB-only NOR chip, the legacy updater's
256-byte erase commands cannot restore cleared bits in the inactive bank's
first unaligned sector. A known factory stock image gives a conservative
bound: subsequent unsuccessful programs can only clear more bits. An exact
raw flash dump also allows checking the fixed fields of the next boot record.

A passing check is NOT proof that an update is safe, installable or bootable.
"""
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ufw_pack import crc16, enc, load_board
from ufw_check import check, Bad, need

SECTOR = 4096


def u32(p, o):
    return struct.unpack_from("<I", p, o)[0]


def header(image, offset):
    need(offset >= 0 and offset + 32 <= len(image), "truncated header")
    h = enc(image[offset:offset + 32], 0xffff)
    need(crc16(h[2:]) == struct.unpack_from("<H", h)[0],
         f"bad header CRC at 0x{offset:x}")
    return h


def layout(image):
    h = header(image, 0)
    need(h[12] == 2 and h[13] in (1, 16), "unsupported flash layout")
    banks = []
    for pos, name in ((0x60, b"app_dir_head"), (0x80, b"app_dir_head2")):
        e = header(image, pos)
        need(e[12] == 0x81 and e[16:].split(b"\0")[0] == name,
             "unexpected bank directory")
        a = u32(e, 4)
        need(a >= 32 and u32(e, 8) == a - 32, "invalid bank address")
        banks.append(a)
    need(0x1020 <= banks[0] < banks[1] and banks[1] in (0x7f020, 0x7f820)
         and all(a % 256 == 32 for a in banks), "unrecognized bank addresses")
    return h[12], h[13], tuple(banks)


def image_of(board, ufw, name):
    check(board, ufw)
    h = enc(ufw[:64], 0xffff)
    count = struct.unpack_from("<H", h, 8)[0]
    found = []
    for i in range(count):
        e = enc(ufw[64 + i * 80:144 + i * 80], 0xffff)
        if e[64:].split(b"\0")[0].decode("latin1") == name:
            off, size = u32(e, 8), u32(e, 12)
            need(off + size <= len(ufw), "truncated flash image")
            found.append(ufw[off:off + size])
    need(len(found) == 1, "flash variant not found or ambiguous")
    return found[0]


def area(image, base):
    h = header(image, base - 32)
    n = u32(h, 8)
    need(n and n <= len(image) - base, "invalid application area length")
    data = image[base:base + n]
    need(crc16(data) == struct.unpack_from("<H", h, 4)[0],
         "application ciphertext CRC mismatch")
    return h, data


def conflicts(old, desired, address):
    need(len(old) == len(desired), "incomplete flash snapshot")
    return [(address + i, a, b) for i, (a, b) in enumerate(zip(old, desired))
            if a & b != b]


def counter_conflicts(old, address, active_counter):
    """Candidate-independent physical boot counter check (not the app version)."""
    need(0 <= active_counter <= 0xffff, "invalid active boot counter")
    desired = enc(bytes(6) + struct.pack("<H", (active_counter + 1) & 0xffff), 0xffff)[6:8]
    return conflicts(old[address + 6:address + 8], desired, address + 6)


def assess(candidate, old, active_bank, exact_dump=False, assume_first_install=False):
    fs, align, banks = layout(candidate)
    need(layout(old) == (fs, align, banks), "candidate changes the local bank geometry")
    need(old[16:32] == candidate[16:32], "candidate has a different product ID")
    need(active_bank in (1, 2), "active bank must be 1 or 2")
    need(exact_dump or active_bank == 2,
         "stock-image mode only models a factory stock bank 1 with bank 2 active")
    target = banks[2 - active_bank]
    info, data = area(candidate, banks[0])
    # The vendor dual-bank updater checks both bank addresses before writing.
    # Its first erase starts at the 32-byte boot record, not app.bin.
    target_start = target - 32
    bank_capacity = banks[1] - banks[0]
    # The model covers the first partially erased sector only. Near the end of
    # a bank, the SDK also caps erases at the bank boundary; reject rather
    # than claim the remaining bytes are all sector-erasable.
    need(len(data) <= bank_capacity - SECTOR, "candidate approaches the bank end; model incomplete")
    boundary = (target_start + SECTOR - 1) & ~(SECTOR - 1)
    limit = min(boundary, target + len(data))
    need(limit <= len(old) or limit <= target, "snapshot lacks the affected prefix")
    payload = conflicts(old[target:limit], data[:limit - target], target) if limit > target else []
    boot = None
    counter = None
    if assume_first_install:
        need(not exact_dump and active_bank == 2, "first-install assumption requires factory stock image and bank 2")
        stock_info, _ = area(old, banks[0])
        stock_counter = struct.unpack_from("<H", stock_info, 6)[0]
        counter = counter_conflicts(old, target_start, (stock_counter + 1) & 0xffff) if target_start != boundary else []
    if exact_dump:
        need(len(old) == 0x100000, "expected an exact raw 1 MiB flash image")
        active_info, _ = area(old, banks[active_bank - 1])
        counter = counter_conflicts(old, target_start, struct.unpack_from('<H', active_info, 6)[0]) if target_start != boundary else []
        if target_start != boundary:
            pcrc, scrc = struct.unpack_from("<HH", info, 2)
            ver = (struct.unpack_from("<H", active_info, 6)[0] + 1) & 0xffff
            # The legacy SDK computes the header CRC over its stack's
            # reserved bytes; those and the CRC cannot be predicted here.
            fixed = enc(struct.pack("<HHHHI", 0, pcrc, scrc, ver, len(data)), 0xffff)[2:]
            boot = conflicts(old[target_start + 2:target_start + 12], fixed, target_start + 2)
        else:
            boot = []
    return {"target": target_start, "boundary": boundary, "alignment": align * 256,
            "payload_conflicts": payload, "boot_conflicts": boot, "counter_conflicts": counter}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", type=Path)
    ap.add_argument("candidate", type=Path, help="existing valid .ufw to assess, not sent to a panel")
    ap.add_argument("--variant", required=True, choices=("flash.bin", "flash2.bin", "flash3.bin", "flash4.bin"))
    ap.add_argument("--active-bank", required=True, type=int, choices=(1, 2))
    old = ap.add_mutually_exclusive_group(required=True)
    old.add_argument("--raw-dump", type=Path, help="exact raw, not decrypted 1 MiB snapshot")
    old.add_argument("--stock-ufw", type=Path, help="known original factory stock .ufw (conditional lower bound)")
    ap.add_argument("--assume-first-install", action="store_true", help="conditional proof: factory counter + 1 is active; no successful subsequent OTA")
    a = ap.parse_args()
    try:
        board = load_board(a.board)
        candidate = image_of(board, a.candidate.read_bytes(), a.variant)
        previous = (a.raw_dump.read_bytes() if a.raw_dump else
                    image_of(board, a.stock_ufw.read_bytes(), a.variant))
        r = assess(candidate, previous, a.active_bank, a.raw_dump is not None, a.assume_first_install)
    except (Bad, OSError, ValueError, struct.error) as e:
        ap.error(str(e))
    print(f"Logical alignment: {r['alignment']} bytes; target boot record: 0x{r['target']:x}")
    print(f"Assuming unsupported 0x81: first affected physical boundary: 0x{r['boundary']:x}")
    if a.stock_ufw:
        print("Conditional: factory bank 1 must have contained this stock image and never been erased.")
    if a.assume_first_install:
        print("Conditional: exactly one successful OTA since the original factory image.")
    blocked = False
    for label, items in (("Application", r["payload_conflicts"]), ("Boot record fixed fields", r["boot_conflicts"]), ("Candidate-independent boot counter", r["counter_conflicts"])):
        if items is None:
            print(f"{label}: unknown (no exact active boot record)")
        else:
            print(f"{label}: {len(items)} conflicting bytes")
            if items:
                blocked = True
                for address, old, desired in items[:8]:
                    print(f"  0x{address:06x}: old={old:02x} desired={desired:02x}, needs 0->1")
    if r["counter_conflicts"]:
        print("NO CANDIDATE can fix the boot counter under these assumptions, even with an identical payload.")
    if blocked:
        print("BLOCKED under these assumptions: this file cannot restore the required bytes with page programming.")
        return 2
    print("NOT DISPROVEN: this is only a necessary-condition check, not permission to flash.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
