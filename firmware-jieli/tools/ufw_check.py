#!/usr/bin/env python3
"""Check a .ufw made by ufw_pack.py (or JieLi's tools): every header and entry checksum, every flash image,
and the app.bin inside each image. With --app, also compare that app.bin with the given file.

usage: python3 -I ufw_check.py <board dir> <file.ufw> [--app app.bin]
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ufw_pack import crc16, enc, load_board, sfc  # noqa: E402


class Bad(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Bad(what)


def check_flash(img, key, name):
    h = enc(img[:32], 0xFFFF)
    need(crc16(h[2:]) == struct.unpack_from("<H", h)[0], f"{name}: header CRC")
    banks = []
    for i in range(5):
        e = enc(img[0x20 + 32 * i:0x40 + 32 * i], 0xFFFF)
        need(crc16(e[2:]) == struct.unpack_from("<H", e)[0], f"{name}: top entry {i} CRC")
        dcrc, addr, length, attr = struct.unpack_from("<HIIB", e, 2)
        ename = e[16:].split(b"\0")[0].decode("latin1")
        if attr in (0x00, 0x02):
            data = img[addr:addr + length]
            plain = enc(data[:16], 0xFFFF) + data[16:] if ename == "uboot.boot" else data
            if ename != "uboot.boot":        # uboot.boot's CRC is of the plain file (its key is per board)
                need(crc16(plain) == dcrc, f"{name}: {ename} data CRC")
        if attr == 0x81 and addr < len(img):
            banks.append(addr)
    need(banks, f"{name}: no app bank inside the image")
    base = banks[0]
    info = enc(img[base - 0x20:base], 0xFFFF)
    need(crc16(info[2:]) == struct.unpack_from("<H", info)[0], f"{name}: bank info CRC")
    pcrc, scrc, _, area_len = struct.unpack_from("<HHHI", info, 2)
    stored = img[base:base + area_len]
    need(crc16(stored) == scrc, f"{name}: stored app area CRC")
    plain = sfc(stored, base, base, key)
    need(crc16(plain) == pcrc, f"{name}: app area CRC (wrong key?)")
    head = plain[:32]
    need(crc16(head[2:]) == struct.unpack_from("<H", head)[0], f"{name}: app_area_head CRC")
    need(crc16(plain[0x20:]) == struct.unpack_from("<H", head, 2)[0], f"{name}: app area data CRC")
    app = None
    for o in range(0x20, 0x120, 0x20):
        e = plain[o:o + 32]
        if e[:2] == b"\xff\xff":
            break
        need(crc16(e[2:]) == struct.unpack_from("<H", e)[0], f"{name}: directory entry at +0x{o:x} CRC")
        dcrc, addr, length, attr = struct.unpack_from("<HIIB", e, 2)
        if attr == 0x82:
            data = plain[addr:addr + length]
            fname = e[16:].split(b"\0")[0].decode("latin1")
            need(crc16(data) == dcrc, f"{name}: {fname} CRC")
            if e[16:24] == b"app.bin\0":
                app = data
    need(app is not None, f"{name}: no app.bin")
    return app


def check(board, ufw):
    key = board["key"]
    h = enc(ufw[:0x40], 0xFFFF)
    need(crc16(h[2:]) == struct.unpack_from("<H", h)[0], "ufw header CRC")
    lcrc, size, count = struct.unpack_from("<HIH", h, 2)
    need(size == len(ufw), f"ufw size {size} but file is {len(ufw)} bytes")
    need(crc16(ufw[0x40:0x40 + count * 0x50]) == lcrc, "ufw entry list CRC")
    apps = {}
    for i in range(count):
        e = enc(ufw[0x40 + i * 0x50:0x40 + (i + 1) * 0x50], 0xFFFF)
        etype, _, dcrc, _, off, length, size2, _, enclen = struct.unpack_from("<HHHHIIIII", e)
        name = e[0x40:].split(b"\0")[0].decode("latin1")
        data = ufw[off:off + length]
        if enclen:
            data = sfc(ufw[off:off + size2], off, 0, key)[:length]
        need(crc16(data) == dcrc, f"{name}: data CRC")
        if name.startswith("flash") and name.endswith(".bin"):
            apps[name] = check_flash(data, key, name)
    need(len(apps) == 4, f"expected 4 flash images, found {len(apps)}")
    first = next(iter(apps.values()))
    need(all(a == first for a in apps.values()), "the flash images hold different app.bin files")
    return first, sorted(apps)


def main():
    ap = argparse.ArgumentParser(description="Check a JieLi .ufw update file.")
    ap.add_argument("board")
    ap.add_argument("ufw")
    ap.add_argument("--app")
    a = ap.parse_args()
    with open(a.ufw, "rb") as f:
        ufw = f.read()
    try:
        app, images = check(load_board(a.board), ufw)
        if a.app:
            with open(a.app, "rb") as f:
                need(f.read() == app, "app.bin inside differs from --app")
    except Bad as e:
        print(f"{a.ufw}: BAD: {e}")
        sys.exit(1)
    print(f"{a.ufw}: OK ({len(ufw)} bytes, {', '.join(images)}, app.bin {len(app)} bytes"
          + (", matches --app)" if a.app else ")"))


if __name__ == "__main__":
    main()
