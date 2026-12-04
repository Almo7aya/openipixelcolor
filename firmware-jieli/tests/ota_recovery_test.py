"""Synthetic encrypted banks; no stock firmware bytes or hardware required."""
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from ota_recovery_batch import candidate_result, variant_from_report
from ota_recovery_check import assess, conflicts, image_of, layout
from ufw_pack import build_ufw, crc16, enc, load_board
from ufw_check import Bad

BOARD = load_board(ROOT / "boards/tr2311r002")
PARTS = {"uboot": b"\x00" * 8168, "cfg_tool": b"\x23" * 256,
         "script_ver": b"1", "ota": b"\x12" * 32}


class RecoveryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.old = build_ufw(BOARD, {**PARTS, "app": b"\x00" * 8192})
        cls.new = build_ufw(BOARD, {**PARTS, "app": b"\xff" * 8192})

    def test_nor_rule(self):
        self.assertEqual(conflicts(b"\x00\xff\x0f", b"\x01\xaa\x07", 100),
                         [(100, 0, 1)])

    def test_old_bank_conflicts(self):
        a = image_of(BOARD, self.old, "flash.bin")
        b = image_of(BOARD, self.new, "flash.bin")
        r = assess(b, a, 2)
        self.assertGreater(len(r["payload_conflicts"]), 0)
        self.assertIsNone(r["boot_conflicts"])
        self.assertEqual(r["alignment"], 256)

    def test_same_image_not_disproven(self):
        a = image_of(BOARD, self.old, "flash.bin")
        self.assertEqual(assess(a, a, 2)["payload_conflicts"], [])
        with self.assertRaises(Bad):
            assess(a, a, 1)

    def test_aligned_variant(self):
        a = image_of(BOARD, self.old, "flash2.bin")
        b = image_of(BOARD, self.new, "flash2.bin")
        r = assess(b, a, 2)
        self.assertEqual(r["target"], r["boundary"])
        self.assertEqual(r["payload_conflicts"], [])
        with self.assertRaises(Bad):
            assess(b, image_of(BOARD, self.old, "flash.bin"), 2)

    def test_dump_boot_record(self):
        a = image_of(BOARD, self.old, "flash.bin")
        _, _, (bank1, bank2) = layout(a)
        raw = bytearray(b"\xff" * 0x100000)
        raw[:len(a)] = a
        info = enc(a[bank1 - 32:bank1], 0xffff)
        n = struct.unpack_from("<I", info, 8)[0]
        raw[bank2 - 32:bank2 + n] = a[bank1 - 32:bank1 + n]
        # Active bank has a valid incremented version.
        h = bytearray(info)
        struct.pack_into("<H", h, 6, 1)
        struct.pack_into("<H", h, 0, crc16(h[2:]))
        raw[bank2 - 32:bank2] = enc(h, 0xffff)
        r = assess(a, raw, 2, True)
        self.assertEqual(r["payload_conflicts"], [])
        self.assertIsNotNone(r["boot_conflicts"])
        # A deliberately cleared required bit is detected even with same app.
        raw[bank1 - 30:bank1 - 20] = b"\x00" * 10
        self.assertGreater(len(assess(a, raw, 2, True)["boot_conflicts"]), 0)

    def test_counter_independent_of_candidate(self):
        a = image_of(BOARD, self.old, "flash.bin")
        b = image_of(BOARD, self.new, "flash.bin")
        r = assess(a, a, 2, assume_first_install=True)
        self.assertEqual(r["payload_conflicts"], [])
        self.assertEqual(len(r["counter_conflicts"]), 1)
        self.assertEqual(r["counter_conflicts"], assess(b, a, 2, assume_first_install=True)["counter_conflicts"])
        self.assertEqual(r["counter_conflicts"][0][1:], (0x7c, 0x7e))
        aligned = image_of(BOARD, self.old, "flash2.bin")
        self.assertEqual(assess(aligned, aligned, 2, assume_first_install=True)["counter_conflicts"], [])

    def test_batch_report_mapping(self):
        for align, vm, name in [(256, 0xcf, "flash.bin"), (4096, 0xc0, "flash2.bin"),
                                (4096, 0xd0, "flash3.bin"), (256, 0xdf, "flash4.bin")]:
            self.assertEqual(variant_from_report({"app": {"ota_failure": {
                "alignment_bytes": align, "vm_start_byte": vm, "active_base_4k": 0x7f}}}), (name, 0x7f))
        with self.assertRaises(ValueError):
            variant_from_report({"app": {}})
        a = image_of(BOARD, self.old, "flash.bin")
        self.assertEqual(candidate_result(a, a, 2, False, True)["status"], "blocked")
        self.assertEqual(candidate_result(a, a, 2, False, False)["status"], "not-disproven")

    def test_bad_header(self):
        a = image_of(BOARD, self.old, "flash.bin")
        bad = bytes([a[0] ^ 1]) + a[1:]
        with self.assertRaises(Bad):
            assess(a, bad, 2)


if __name__ == "__main__":
    unittest.main()
