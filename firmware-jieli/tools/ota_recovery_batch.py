#!/usr/bin/env python3
"""Assess existing UFW candidates without modifying any packages or talking to a device."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import struct

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ota_recovery_check import assess, image_of, layout
from ufw_pack import load_board
from ufw_check import Bad

VARIANTS = {(256, 0xcf): "flash.bin", (4096, 0xc0): "flash2.bin",
            (4096, 0xd0): "flash3.bin", (256, 0xdf): "flash4.bin"}


def variant_from_report(report):
    """Only infer a layout from a valid D2 failure note. No note is not an erase diagnosis."""
    note = (report.get("app") or {}).get("ota_failure")
    if not note:
        raise ValueError("report has no D2 OTA failure note; specify --variant and --active-bank")
    key = (note.get("alignment_bytes"), note.get("vm_start_byte"))
    if key not in VARIANTS:
        raise ValueError(f"unrecognized alignment/VM combination: {key}")
    return VARIANTS[key], note.get("active_base_4k")


def candidate_result(candidate, previous, active, exact, first_install):
    r = assess(candidate, previous, active, exact, first_install)
    fields = {k: None if r[k] is None else len(r[k])
              for k in ("payload_conflicts", "boot_conflicts", "counter_conflicts")}
    return {**fields, "status": "blocked" if any(fields.values()) else "not-disproven",
            "target_boot_record": hex(r["target"]), "next_sector": hex(r["boundary"])}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("board", type=Path)
    p.add_argument("candidates", type=Path, nargs="+")
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument("--stock-ufw", type=Path)
    source.add_argument("--raw-dump", type=Path)
    p.add_argument("--report", type=Path, help="JSON report from recovery.html")
    p.add_argument("--variant", choices=tuple(VARIANTS.values()))
    p.add_argument("--active-bank", type=int, choices=(1, 2))
    p.add_argument("--assume-first-install", action="store_true")
    a = p.parse_args()
    try:
        b = load_board(a.board)
        base = None
        if a.report:
            inferred, base = variant_from_report(json.loads(a.report.read_text()))
            if a.variant and a.variant != inferred:
                raise ValueError("explicit variant conflicts with D2 report")
            a.variant = inferred
        if not a.variant:
            raise ValueError("specify --variant or supply a D2 report")
        source_bytes = (a.raw_dump or a.stock_ufw).read_bytes()
        old = source_bytes if a.raw_dump else image_of(b, source_bytes, a.variant)
        banks = layout(old)[2]
        if base is not None:
            matches = [i for i, addr in enumerate(banks, 1) if addr >> 12 == base]
            if len(matches) != 1 or (a.active_bank and a.active_bank != matches[0]):
                raise ValueError("reported running bank does not match image geometry")
            a.active_bank = matches[0]
        if a.active_bank is None:
            raise ValueError("specify --active-bank or provide D2 report with bank")
        if a.assume_first_install and (a.raw_dump or a.active_bank != 2):
            raise ValueError("first-install assumption needs stock image and active bank 2")
    except (Bad, OSError, ValueError, TypeError, struct.error) as e:
        p.error(str(e))

    results = []
    for path in a.candidates:
        record = {"file": path.name}
        try:
            data = path.read_bytes()
            record["sha256"] = hashlib.sha256(data).hexdigest()
            record.update(candidate_result(image_of(b, data, a.variant), old, a.active_bank,
                                           bool(a.raw_dump), a.assume_first_install))
        except (Bad, OSError, ValueError, struct.error) as e:
            record.update(status="invalid-or-unsupported", error=str(e))
        results.append(record)
    print(json.dumps({"variant": a.variant, "active_bank": a.active_bank,
                      "source_sha256": hashlib.sha256(source_bytes).hexdigest(),
                      "assume_first_install": a.assume_first_install,
                      "warning": "Necessary conditions only; never authorizes flashing.",
                      "results": results}, indent=2))
    return 0 if any(r["status"] == "not-disproven" for r in results) else 2


if __name__ == "__main__":
    sys.exit(main())
