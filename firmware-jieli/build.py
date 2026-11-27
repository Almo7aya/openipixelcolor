#!/usr/bin/env python3
"""Build openipixelcolor for a JieLi panel: app.bin with JieLi's AC63 SDK and toolchain, packed into a .ufw.

usage: python3 -I build.py [--sdk DIR] [--toolchain DIR] [--board tr2410r003] [--version N] [--out DIR] [-j N]

Needs (see README.md): JieLi's Linux toolchain (default ~/jieli/toolchain) and a clone of
https://github.com/Jieli-Tech/fw-AC63_BT_SDK at SDK_COMMIT (default ~/jieli/fw-AC63_BT_SDK). The build works in
that clone: it applies sdk.patch (the SDK's settings this panel needs), links this repository into it as
apps/oipc, and runs the SDK's own Makefile for the AC635N ("br23") with the source list changed: the SDK
example's Bluetooth server (ble_trans.c) is replaced by ours, and the app (firmware/src/app) and the JieLi
platform layer (firmware-jieli/src) are added.
"""
import argparse
import os
import resource
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(HERE, "tools"))
import ufw_check  # noqa: E402
import ufw_pack  # noqa: E402

SDK_COMMIT = "fdc018de81629e21e594d677cf05f87d288be0f0"
BOARD_DIR = "apps/spp_and_le/board/br23"            # AC635N
UP = "../../../.."                                    # from BOARD_DIR to the SDK root (the Makefile's ROOT_PREFIX)
REPLACED = [f"{UP}/apps/spp_and_le/examples/trans_data/ble_trans.c"]
APP_SKIP = {"app_port.c", "ota.c"}                    # the other boards' platform pieces
FAMILY = {"tr2410r003": 23}
PANEL = {"tr2410r003": "48x24"}


def run(cmd, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode:
        sys.exit(f"failed: {' '.join(cmd[:4]) if isinstance(cmd, list) else cmd} ...")
    return r


def make_var(sdk, toolchain, name):
    """the value of a variable of the SDK's Makefile"""
    helper = f"include Makefile\nprint-%:\n\t@echo $($*)\n"
    r = subprocess.run(["make", "-s", "-f", "-", f"print-{name}", f"TOOL_DIR={toolchain}/pi32v2/bin"],
                       input=helper, text=True, capture_output=True, cwd=os.path.join(sdk, BOARD_DIR))
    if r.returncode:
        sys.exit(f"can't read {name} from the SDK's Makefile:\n{r.stderr}")
    return r.stdout.split()


def prepare_sdk(sdk):
    head = subprocess.run(["git", "-C", sdk, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if head != SDK_COMMIT:
        print(f"warning: the SDK is at {head or '?'}, this build was made for {SDK_COMMIT}")
    patch = os.path.join(HERE, "sdk.patch")
    applied = subprocess.run(["git", "-C", sdk, "apply", "--reverse", "--check", patch], capture_output=True).returncode == 0
    if not applied:
        run(["git", "-C", sdk, "apply", patch])
        print("applied sdk.patch")
    link = os.path.join(sdk, "apps", "oipc")
    if os.path.islink(link) and os.path.realpath(link) != ROOT:
        os.unlink(link)
    if not os.path.lexists(link):
        os.symlink(ROOT, link)


def sources():
    ours = sorted(f for f in os.listdir(os.path.join(HERE, "src")) if f.endswith(".c"))
    app = sorted(f for f in os.listdir(os.path.join(ROOT, "firmware", "src", "app")) if f.endswith(".c") and f not in APP_SKIP)
    return ([f"{UP}/apps/oipc/firmware-jieli/src/{f}" for f in ours]
            + [f"{UP}/apps/oipc/firmware/src/app/{f}" for f in app]
            + [f"{UP}/apps/oipc/firmware/src/drv/gamma_lut.c"])


def main():
    home = os.path.expanduser("~")
    ap = argparse.ArgumentParser(description="Build openipixelcolor for a JieLi panel.")
    ap.add_argument("--sdk", default=os.path.join(home, "jieli", "fw-AC63_BT_SDK"))
    ap.add_argument("--toolchain", default=os.path.join(home, "jieli", "toolchain"))
    ap.add_argument("--board", default="tr2410r003", choices=sorted(FAMILY))
    ap.add_argument("--version", type=int, default=100)
    ap.add_argument("--out", default=os.path.join(HERE, "build"))
    ap.add_argument("-j", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--clean", action="store_true", help="build every file again (the CI does)")
    a = ap.parse_args()
    sdk, tc = os.path.abspath(a.sdk), os.path.abspath(a.toolchain)
    tool_dir = os.path.join(tc, "pi32v2", "bin")

    prepare_sdk(sdk)
    if a.clean:
        shutil.rmtree(os.path.join(sdk, BOARD_DIR, "objs_oipc"), ignore_errors=True)
    src =[f for f in make_var(sdk, tc, "c_SRC_FILES") if f not in REPLACED] + sources()
    includes = [f"-I{UP}/apps/oipc/firmware/src", f"-I{UP}/apps/oipc/firmware-jieli/src"] + make_var(sdk, tc, "INCLUDES")
    defines = make_var(sdk, tc, "DEFINES") + [f"-DBOARD_FAMILY={FAMILY[a.board]}", "-DANIM_SLOTS_INT=0u",
                                               f"-DFW_VERSION={a.version}"]

    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)   # the linker opens many files (JieLi's README)
    resource.setrlimit(resource.RLIMIT_NOFILE, (min(8192, hard), hard))
    run(["make", "-C", os.path.join(sdk, BOARD_DIR), f"-j{a.j}", f"TOOL_DIR={tool_dir}", "BUILD_DIR=objs_oipc",
         "RUN_POST_SCRIPT=true", "c_SRC_FILES=" + " ".join(src), "INCLUDES=" + " ".join(includes),
         "DEFINES=" + " ".join(defines)])

    elf = os.path.join(sdk, "cpu", "br23", "tools", "sdk.elf")
    os.makedirs(a.out, exist_ok=True)
    parts = []
    for sec in (".text", ".data"):
        p = os.path.join(a.out, f"app{sec}.bin")
        run([os.path.join(tool_dir, "objcopy"), "-O", "binary", "-j", sec, elf, p])
        with open(p, "rb") as f:
            parts.append(f.read())
        os.remove(p)
    app = b"".join(parts)
    with open(os.path.join(a.out, "app.bin"), "wb") as f:
        f.write(app)

    board = ufw_pack.load_board(os.path.join(HERE, "boards", a.board))
    ufw = ufw_pack.build_ufw(board, ufw_pack.sdk_parts(os.path.join(sdk, "cpu", "br23", "tools"), app))
    name = os.path.join(a.out, f"openipixelcolor-{a.version}-family{FAMILY[a.board]}-{PANEL[a.board]}.ufw")
    with open(name, "wb") as f:
        f.write(ufw)
    got, _ = ufw_check.check(board, ufw)
    if got != app:
        sys.exit("the packed file doesn't hold the app that was built")
    print(f"app.bin {len(app)} bytes (.text {len(parts[0])}, .data {len(parts[1])})")
    print(f"{name}: {len(ufw)} bytes, checked")


if __name__ == "__main__":
    main()
