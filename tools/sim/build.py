"""Build the PC simulator (tools/sim/sim.c + firmware/src/app) for one drawing size.

    python tools/sim/build.py [--family N | --size WxH] [--out sim] [--no-werror] [--cc "gcc -fsanitize=address"]

--family: a board from firmware/boards.json (its drawing size: the JieLi boards draw at the panel's size);
--size: any drawing size (needs polar tables for it: tools/gen_tables.py). Default: 32 x 32.
"""
import argparse
import pathlib
import shlex
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
APP = ROOT / "firmware" / "src" / "app"
# the same files the panel preview runs (tools/wasm/build.py), nothing hardware specific
SOURCES = ["gfx", "effects", "fx_more", "fx_demo", "fx_sim", "fx_finals", "fx_synth", "emblem", "modes", "clockface",
           "clockface2", "clockface3", "tables", "font5x7", "settings", "textfx", "anim", "screens"]


def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--family", type=int)
    g.add_argument("--size")
    ap.add_argument("--out", default="sim")
    ap.add_argument("--no-werror", action="store_true")
    ap.add_argument("--cc", default="gcc")
    a = ap.parse_args()
    defs = []
    if a.family is not None:
        defs.append(f"-DBOARD_FAMILY={a.family}")
    if a.size:
        w, h = a.size.lower().split("x")
        defs += [f"-DBOARD_W={int(w)}", f"-DBOARD_H={int(h)}"]
    cmd = [*shlex.split(a.cc), "-O2", "-std=gnu11", "-Wall", "-Wextra", *([] if a.no_werror else ["-Werror"]), *defs, f"-I{APP}",
           str(ROOT / "tools" / "sim" / "sim.c"), *[str(APP / f"{s}.c") for s in SOURCES], "-o", a.out]
    sys.exit(subprocess.run(cmd).returncode)


if __name__ == "__main__":
    main()
