"""Synthetic tests: no vendor firmware, no BLE and no device writes."""
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from ota_recovery_generate import Flash, crc, entries, generate, solve, MARKER, END_MARKER, padding_manifest, read_manifest
from ota_recovery_check import area, assess, image_of, layout
from ufw_pack import build_ufw, crc16, enc, load_board
from ufw_check import Bad, check

BOARD = load_board(ROOT / "boards/tr2311r002")
PARTS = {"uboot": bytes(8168), "cfg_tool": b"\x23" * 256,
         "script_ver": b"1", "ota": b"\x12" * 32}


class GenerateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = b"\x56" * 8184 + b"\xff" * 8
        cls.ufw = build_ufw(BOARD, {**PARTS, "app": cls.app})
        cls.image = image_of(BOARD, cls.ufw, "flash.bin")
        cls.flash = Flash(cls.image, BOARD["key"])
        _, _, (cls.bank1, cls.bank2) = layout(cls.image)

    def raw(self, active_counter=1):
        raw = bytearray(b"\xff" * 0x100000)
        raw[:len(self.image)] = self.image
        h, data = area(self.image, self.bank1)
        h = bytearray(h)
        struct.pack_into("<H", h, 6, active_counter)
        struct.pack_into("<H", h, 0, crc(h[2:]))
        raw[self.bank2 - 32:self.bank2] = enc(h, 0xffff)
        raw[self.bank2:self.bank2 + len(data)] = data
        return raw

    def compatible_raw(self):
        raw = self.raw()
        # Synthetic prior damage: preserve only the bits needed by a known
        # valid solution with modified reserved padding. Boot reserved/CRC
        # bytes are erased, but the real device may not have that property.
        target = self.bank1 - 32
        prefix = ((target + 4095) & ~4095) - self.bank1
        tuned = bytearray(self.app)
        tuned[-8:] = bytes.fromhex("0123456789abcdef")
        fields = self.flash.constrained_bytes(tuned, prefix, 2)
        raw[self.bank1:self.bank1 + prefix] = fields[:prefix]
        raw[target:target + 32] = b"\xff" * 32
        raw[target + 2:target + 12] = fields[prefix:]
        return raw

    def test_crc_and_linear_solver(self):
        self.assertEqual(crc(self.app), crc16(self.app))
        self.assertEqual(solve([0b101, 0b011], 0b110), (3, 2))
        self.assertEqual(solve([0b101, 0b011], 0b001), (None, 2))

    def test_factory_counter_blocks_all_candidates(self):
        report, output = generate(BOARD, self.ufw, self.raw(), "flash.bin", 2, [(8184, 8)])
        self.assertEqual(report["status"], "blocked-boot-counter")
        self.assertIsNone(output)

    def test_crc_tuning_and_repacking_all_variants(self):
        raw = self.compatible_raw()
        initial = assess(self.image, raw, 2, exact_dump=True)
        self.assertTrue(initial["payload_conflicts"] or initial["boot_conflicts"])
        report, output = generate(BOARD, self.ufw, raw, "flash.bin", 2, [(8184, 8)])
        self.assertEqual(report["status"], "candidate-not-disproven")
        self.assertGreater(report["modified_app_bytes"], 0)
        app, names = check(BOARD, output)
        self.assertEqual(app[:-8], self.app[:-8])
        self.assertEqual(len(names), 4)
        image = image_of(BOARD, output, "flash.bin")
        final = assess(image, raw, 2, exact_dump=True)
        self.assertFalse(any(final[k] for k in ("payload_conflicts", "boot_conflicts", "counter_conflicts")))
        # Non-flash entries are byte-identical.
        before, after = entries(self.ufw), entries(output)
        for name, (_, _, off, size) in before.items():
            if name not in names:
                self.assertEqual(self.ufw[off:off+size], output[off:off+size])
                self.assertEqual(before[name], after[name])

    def test_no_padding_or_immutable_code_conflict(self):
        raw = self.compatible_raw()
        report, output = generate(BOARD, self.ufw, raw, "flash.bin", 2, [])
        self.assertEqual(report["status"], "blocked-fixed-prefix-or-crc")
        self.assertIsNone(output)
        raw[self.bank1 + 0x120] = 0
        # Ensure that at least one immutable ciphertext bit must be restored.
        self.assertNotEqual(self.flash.cipher[0x120], 0)
        report, output = generate(BOARD, self.ufw, raw, "flash.bin", 2, [(8184, 8)])
        self.assertEqual(report["status"], "blocked-fixed-prefix-or-crc")
        self.assertIsNone(output)

    def test_manifest_is_hash_bound(self):
        app = b"\x56" * 8192 + MARKER + b"\xff" * 32 + END_MARKER
        ufw = build_ufw(BOARD, {**PARTS, "app": app})
        m = padding_manifest(app, ufw, "tr2311r002")
        self.assertEqual(read_manifest(BOARD, ufw, m), [(8192 + len(MARKER), 32)])
        with self.assertRaises(Bad):
            read_manifest(BOARD, ufw, {**m, "padding": [[0, 32]]})
        with self.assertRaises(Bad):
            padding_manifest(app + app, ufw, "tr2311r002")

    def test_reject_padding_not_reserved(self):
        raw = self.compatible_raw()
        with self.assertRaises(Bad):
            generate(BOARD, self.ufw, raw, "flash.bin", 2, [(0, 8)])
        with self.assertRaises(Bad):
            generate(BOARD, self.ufw, raw, "flash.bin", 2, [(8183, 8)])
        with self.assertRaises(Bad):
            generate(BOARD, self.ufw, raw, "flash.bin", 2, [(8184, 8), (8184, 1)])
        with self.assertRaises(Bad):
            generate(BOARD, self.ufw, raw[:-1], "flash.bin", 2, [(8184, 8)])


if __name__ == "__main__":
    unittest.main()
