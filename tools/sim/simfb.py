"""Read the simulator's frame files (frames.bin, previews.bin, screens.bin, anim_frames.bin).

A file starts with a 32-byte header "simfb <w> <h>" (the drawing size the simulator was built for), then
records of a 32-byte label and w * h * 3 RGB bytes, rows from the top. Files without the header are 32 x 32.
"""
from collections import OrderedDict


def read(path):
    """-> (w, h, [(label, rgb bytes), ...]) in file order"""
    data = open(path, "rb").read()
    w = h = 32
    off = 0
    if data.startswith(b"simfb "):
        _, w, h = data[:32].split(b"\0")[0].split()
        w, h, off = int(w), int(h), 32
    n = 32 + w * h * 3
    recs = [(data[i:i + 32].split(b"\0")[0].decode(), data[i + 32:i + n]) for i in range(off, len(data) - n + 1, n)]
    return w, h, recs


def groups(path):
    """-> (w, h, {label: [rgb bytes, ...]}) in the order the labels first come"""
    w, h, recs = read(path)
    out = OrderedDict()
    for label, px in recs:
        out.setdefault(label, []).append(px)
    return w, h, out
