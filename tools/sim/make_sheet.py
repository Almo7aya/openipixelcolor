"""Turn a simulator frame file (frames.bin, previews.bin, ...) into a labelled contact sheet PNG
(rows = scenes, frames scaled up). Works at any drawing size (simfb.py).

usage: python make_sheet.py frames.bin sheet.png [label prefix ...] [--max N]
  label prefixes: only those scenes (e.g. "clock 03" "effect 1"); --max: at most N frames a row
"""
import os
import sys

from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import simfb  # noqa: E402

args = sys.argv[1:]
limit = 0
if "--max" in args:
    i = args.index("--max")
    limit = int(args[i + 1])
    del args[i:i + 2]
src, dst, *prefixes = args
w, h, rows = simfb.groups(src)
if prefixes:
    rows = {k: v for k, v in rows.items() if k.startswith(tuple(prefixes))}
if limit:
    rows = {k: v[::max(1, len(v) // limit)][:limit] for k, v in rows.items()}

S = max(1, min(4, 512 // max(w, h) if max(w, h) > 128 else 4))    # 4x, less for the widest panels
GAP, LABEL = 4, 120
cols = max(len(v) for v in rows.values())
W = LABEL + cols * (w * S + GAP)
H = len(rows) * (h * S + GAP)
sheet = Image.new("RGB", (W, H), (40, 40, 48))
draw = ImageDraw.Draw(sheet)
for r, (name, frames) in enumerate(rows.items()):
    y = r * (h * S + GAP)
    draw.text((6, y + h * S // 2 - 6), name, fill=(230, 230, 230))
    for c, fr in enumerate(frames):
        img = Image.frombytes("RGB", (w, h), fr).resize((w * S, h * S), Image.NEAREST)
        sheet.paste(img, (LABEL + c * (w * S + GAP), y))
sheet.save(dst)
print(f"{len(rows)} scenes at {w}x{h} -> {dst} ({W}x{H})")
