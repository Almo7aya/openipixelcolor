#!/usr/bin/env python3
"""Pack an app.bin built with JieLi's AC63 SDK into a .ufw update file for an iPixel Color panel.

usage: python3 -I ufw_pack.py <board dir> <sdk tools dir> <app.bin> <out.ufw> [--ota <ota.bin>]

  <board dir>      firmware-jieli/boards/<model>: board.json, isd_config.ini, key_check.bin, wp_flash.bin,
                   blimit.bin
  <sdk tools dir>  <SDK>/cpu/br23/tools: uboot.boot, cfg_tool.bin, script.ver, ota.bin

The file layout is the one JieLi's own tools make (isd_download, fw_add, ufw_maker), written here from
scratch so the build runs anywhere Python does:

- A .ufw is a 0x40-byte header, a list of 0x50-byte entries, then the entries' data from 0x400, each padded
  with 0xFF to 32 bytes. It holds four flash images (256-byte or 4 KiB sectors, two reserved-area layouts);
  the panel's update code picks the one that matches its flash.
- A flash image is a 32-byte header, five top-level entries (uboot.boot, isd_config.ini, the two app
  banks, key_mac), uboot.boot, a compact isd_config, a bank info header and the app area: a directory
  (app_area_head, app.bin, cfg_tool.bin, VM, PRCT, BTIF), app.bin and cfg_tool.bin.
- ENC(key) XORs data with a 16-bit LFSR (polynomial 0x1021) stream, one byte per step. SFC(key, base)
  applies ENC to 32-byte blocks counted from `base`, each with key ^ ((block - base) >> 2).
  Headers and entries use ENC(0xFFFF); uboot.boot's body uses one ENC stream with the board's uboot key;
  the app area uses SFC(board key, area start); the small .ufw entries use SFC(board key, 0) at their
  offset in the .ufw.
- Every checksum is CRC16 (polynomial 0x1021, initial value 0).
"""
import argparse
import json
import os
import re
import struct

# ---------------------------------------------------------------------------------------------- CRC, ciphers
_TAB = []
for _i in range(256):
    _c = _i << 8
    for _ in range(8):
        _c = ((_c << 1) ^ 0x1021) & 0xFFFF if _c & 0x8000 else (_c << 1) & 0xFFFF
    _TAB.append(_c)


def crc16(data, crc=0):
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ _TAB[((crc >> 8) ^ b) & 0xFF]
    return crc


def _stream(key, n):
    out = bytearray(n)
    for i in range(n):
        out[i] = key & 0xFF
        key = ((key << 1) ^ (0x1021 if key & 0x8000 else 0)) & 0xFFFF
    return bytes(out)


def enc(data, key):
    return bytes(a ^ b for a, b in zip(data, _stream(key, len(data))))


def sfc(data, addr, base, key):
    """ENC for data at `addr` of an SFC area that starts at `base` (the same call decrypts)"""
    out = bytearray(len(data))
    i = 0
    while i < len(data):
        a = addr + i
        blk = base + ((a - base) & ~31)
        n = min(blk + 32 - a, len(data) - i)
        s = _stream((key ^ ((blk - base) >> 2)) & 0xFFFF, a - blk + n)[a - blk:]
        out[i:i + n] = bytes(x ^ y for x, y in zip(data[i:i + n], s))
        i += n
    return bytes(out)


def align(x, a):
    return (x + a - 1) // a * a


# ---------------------------------------------------------------------------------------------- board
def _num(v):
    return int(v, 0) if isinstance(v, str) else v


def load_board(path):
    with open(os.path.join(path, "board.json")) as f:
        b = json.load(f)
    for k in ("key", "uboot_key", "entry", "size_for_burner", "header_res", "ufw_w4", "vm_tag"):
        b[k] = _num(b[k])
    for v in b["variants"]:
        for k in ("sector", "flash", "bank2", "dir_crc"):
            v[k] = _num(v[k])
        for k in ("key_mac", "vm", "prct", "btif"):
            v[k] = tuple(_num(x) for x in v[k])
    for name in ("isd_config.ini", "key_check.bin", "wp_flash.bin", "blimit.bin"):
        with open(os.path.join(path, name), "rb") as f:
            b[name] = f.read()
    return b


def compact_config(ini, key_check):
    """The isd_config stored in flash: the key check, then [SYS_CFG_PARAM] as [value length][name\\0][value];
    numbers are 32-bit little-endian, anything else is text"""
    out = bytearray(key_check)
    section = None
    for line in ini.decode("latin1").splitlines():
        line = line.split("//")[0].strip()
        if line.startswith("["):
            section = line.strip("[]")
            continue
        m = re.match(r"(\w+)\s*=\s*([^;]*);", line)
        if section != "SYS_CFG_PARAM" or not m:
            continue
        name, value = m.group(1), m.group(2).strip()
        if re.fullmatch(r"0[xX][0-9a-fA-F]+|\d+", value):
            data = struct.pack("<I", int(value, 0))
        else:
            data = value.encode()
        out += bytes([len(data)]) + name.encode() + b"\0" + data
    return bytes(out)


# the trailer JieLi's ufw_maker writes: the key check, a constant, "JLUFW"
_TAIL_CONST = bytes.fromhex("139265367342")


def tail(key_check):
    t = key_check + _TAIL_CONST
    return t + b"\0" * (0x30 - len(t)) + b"JLUFW" + b"\0" * 11


# ---------------------------------------------------------------------------------------------- flash image
def _name16(name, last4=None):
    b = name.encode() + b"\0"
    b += b"\xff" * (16 - len(b))
    return b if last4 is None else b[:12] + last4


def _entry(dcrc, addr, length, attr, res, index, name16):
    body = struct.pack("<HIIBBH", dcrc, addr, length, attr, res, index) + name16
    return struct.pack("<H", crc16(body)) + body


def _flash_header(b, v):
    s = _stream(0xFFFF, 32)
    # vid and pid are stored so that they read as plain text in the image (empty = raw 0xFF wildcard,
    # which JieLi's dual_bank_update_loop accepts for boards whose factory PID string isn't known)
    vid_raw = b"\xff" * 4 if not b["vid"] else b["vid"].encode()
    vid = bytes(x ^ y for x, y in zip(vid_raw, s[4:8]))
    pid_raw = b"\xff" * 16 if not b["pid"] else b["pid"].encode()
    pid_raw += b"\xff" * (16 - len(pid_raw))
    pid = bytes(x ^ y for x, y in zip(pid_raw, s[16:32]))
    body = struct.pack("<H4sIBBBB16s", b["size_for_burner"], vid, v["flash"], b["fs_version"],
                       v["header_align"], b["header_res"], b["header_opt"], pid)
    return enc(struct.pack("<H", crc16(body)) + body, 0xFFFF)


def build_flash(b, v, parts):
    key, sector = b["key"], v["sector"]
    uboot, isd = parts["uboot"], parts["isd_flash"]
    app, cfg = parts["app"], parts["cfg_tool"]
    uboot_at = 0xC0
    isd_at = uboot_at + len(uboot)
    bank = align(isd_at + len(isd), sector) + 0x20          # the app directory; its info header sits before it
    app_off = 0x120
    cfg_off = app_off + len(app)
    area_len = cfg_off + len(cfg)
    # JieLi's tool leaves room after the area: 8 bytes before a sector's end it adds another sector (the
    # vendor's 96 x 16 file 18.21), 32 bytes before it doesn't (48 x 24, 23.11)
    total = align(bank + area_len + 0x20, sector)

    files = b"".join([
        _entry(crc16(app), app_off, len(app), 0x82, 0xFF, 0, _name16("app.bin")),
        _entry(crc16(cfg), cfg_off, len(cfg), 0x82, 0xFF, 0, _name16("cfg_tool.bin")),
        _entry(0xFFFF, v["vm"][0], v["vm"][1], 0x12, 0x81, 0, _name16("VM", struct.pack("<I", b["vm_tag"]))),
        _entry(0xFFFF, v["prct"][0], v["prct"][1], 0x92, 0x82, 0, _name16("PRCT", b"CODE")),
        _entry(0xFFFF, v["btif"][0], v["btif"][1], 0x92, 0x81, 1, _name16("BTIF", b"AUTO")),
    ])
    rest = files + b"\xff" * (app_off - 0x20 - len(files)) + app + cfg
    plain = _entry(crc16(rest), b["entry"], area_len, 0x83, 0xFF, 1, _name16("app_area_head")) + rest
    area = sfc(plain, bank, bank, key)
    info = struct.pack("<HHHI", crc16(plain), crc16(area), 0, area_len) + b"\xff" * 20
    info = enc(struct.pack("<H", crc16(info)) + info, 0xFFFF)

    top = [
        _entry(crc16(uboot), uboot_at, len(uboot), 0x00, 0x00, 0, _name16("uboot.boot")),
        _entry(crc16(isd), isd_at, len(isd), 0x02, 0x80, 0, _name16("isd_config.ini")),
        _entry(v["dir_crc"], bank, bank - 0x20, 0x81, 0xFF, 0, _name16("app_dir_head")),
        _entry(v["dir_crc"], v["bank2"], v["bank2"] - 0x20, 0x81, 0xFF, 0, _name16("app_dir_head2")),
        _entry(0xFFFF, v["key_mac"][0], v["key_mac"][1], 0x12, 0x01, 0xFFFF, _name16("key_mac")),
    ]
    img = bytearray(b"\xff" * total)
    img[0:32] = _flash_header(b, v)
    for i, e in enumerate(top):
        img[0x20 + 32 * i:0x40 + 32 * i] = enc(e, 0xFFFF)
    img[uboot_at:isd_at] = enc(uboot[:16], 0xFFFF) + enc(uboot, b["uboot_key"])[16:]
    img[isd_at:isd_at + len(isd)] = isd
    img[bank - 0x20:bank] = info
    img[bank:bank + area_len] = area
    return bytes(img)


# ---------------------------------------------------------------------------------------------- .ufw
def build_ufw(b, parts):
    parts = dict(parts)
    parts.setdefault("isd_flash", compact_config(b["isd_config.ini"], b["key_check.bin"]))
    flash = {v["type"]: (v["name"], build_flash(b, v, parts)) for v in b["variants"]}
    order = [  # type, name, data, SFC-encrypted
        (0,) + flash[0] + (False,),
        (2, "info.log", b"", False),
        (238, "wp_flash.bin", b["wp_flash.bin"], True),
        (52, "isd_config.ini", b["isd_config.ini"], True),
        (100, "ota.bin", parts["ota"], False),
        (251, "script.ver", parts["script_ver"], True),
        (32,) + flash[32] + (False,),
        (33,) + flash[33] + (False,),
        (34,) + flash[34] + (False,),
        (161, "blimit.bin", b["blimit.bin"], True),
        (255, "tail.bin", tail(b["key_check.bin"]), False),
    ]
    entries, blobs, off = [], [], 0x400
    for idx, (etype, name, data, encrypted) in enumerate(order):
        size2 = align(len(data), 32)
        padded = data + b"\xff" * (size2 - len(data))
        blobs.append(sfc(padded, off, 0, b["key"]) if encrypted else padded)
        e = struct.pack("<HHHHIIIII", etype, idx, crc16(data), 0, off, len(data), size2, 0,
                        size2 if encrypted else 0)
        entries.append(enc(e + b"\0" * (0x40 - len(e)) + name.encode().ljust(16, b"\0"), 0xFFFF))
        off += size2
    elist = b"".join(entries)
    body = struct.pack("<HIHHI", crc16(elist), off, len(order), b["ufw_w3"], b["ufw_w4"])
    body += b["chip"].encode().ljust(48, b"\0")
    out = enc(struct.pack("<H", crc16(body)) + body, 0xFFFF) + elist
    return out + b"\xff" * (0x400 - len(out)) + b"".join(blobs)


def sdk_parts(sdk_tools, app, ota=None):
    def read(name):
        with open(os.path.join(sdk_tools, name), "rb") as f:
            return f.read()
    return {"app": app, "uboot": read("uboot.boot"), "cfg_tool": read("cfg_tool.bin"),
            "script_ver": read("script.ver"), "ota": ota if ota is not None else read("ota.bin")}


def main():
    ap = argparse.ArgumentParser(description="Pack app.bin into a .ufw update file for a JieLi panel.")
    ap.add_argument("board")
    ap.add_argument("sdk_tools")
    ap.add_argument("app")
    ap.add_argument("out")
    ap.add_argument("--ota", help="use this ota.bin instead of the SDK's")
    a = ap.parse_args()
    with open(a.app, "rb") as f:
        app = f.read()
    ota = None
    if a.ota:
        with open(a.ota, "rb") as f:
            ota = f.read()
    data = build_ufw(load_board(a.board), sdk_parts(a.sdk_tools, app, ota))
    with open(a.out, "wb") as f:
        f.write(data)
    print(f"{a.out}: {len(data)} bytes")


if __name__ == "__main__":
    main()
