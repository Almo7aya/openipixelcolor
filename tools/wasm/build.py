"""Builds the panel preview for the web UI: the firmware's display code (firmware/src/app) plus
tools/wasm/panel.c, once per drawing size: webui/panel.wasm (32 x 32) and webui/panel-<w>x<h>.wasm for each
JieLi panel in firmware/boards.json (they draw at their own size; webui/js/virtual.js lists them too).
Needs clang with the wasm32 target and wasm-ld (LLVM).

    python tools/wasm/build.py [--clang PATH] [--out DIR] [--size WxH]
"""
import argparse
import json
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
APP = ROOT / "firmware" / "src" / "app"
sys.path.insert(0, str(ROOT / "tools" / "sim"))
from build import SOURCES  # noqa: E402  the same files the PC simulator runs, nothing hardware specific


def sizes():
    boards = json.loads((ROOT / "firmware" / "boards.json").read_text(encoding="utf-8"))["boards"]
    out = ["32x32"]
    for b in boards:
        if b["chip"] == "jieli" and b["panel"] not in out:
            out.append(b["panel"])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clang", default=shutil.which("clang") or "clang")
    ap.add_argument("--out", default=str(ROOT / "webui"))
    ap.add_argument("--size", help="one size (WxH) instead of all")
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    for size in [a.size] if a.size else sizes():
        w, h = (int(v) for v in size.split("x"))
        dst = out / ("panel.wasm" if (w, h) == (32, 32) else f"panel-{w}x{h}.wasm")
        cmd = [a.clang, "--target=wasm32", "-O2", "-std=gnu11", "-ffreestanding", "-nostdlib",
               "-Wall", "-Wextra", "-Wno-unused-parameter", f"-I{APP}", f"-DBOARD_W={w}", f"-DBOARD_H={h}",
               "-Wl,--no-entry", "-Wl,--strip-all", "-Wl,--export-memory", "-Wl,-z,stack-size=65536",
               "-o", str(dst), str(ROOT / "tools" / "wasm" / "panel.c"), *[str(APP / f"{s}.c") for s in SOURCES]]
        r = subprocess.run(cmd)
        if r.returncode:
            sys.exit(r.returncode)
        print(f"{dst}: {dst.stat().st_size} bytes")


if __name__ == "__main__":
    main()
