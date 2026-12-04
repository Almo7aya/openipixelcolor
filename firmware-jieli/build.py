#!/usr/bin/env python3
"""Build openipixelcolor for the JieLi panels: app.bin with JieLi's AC63 SDK and toolchain, packed into a .ufw.

usage: python3 -I build.py [--sdk DIR] [--toolchain DIR] [--board all|tr2410r003|...] [--version N] [--out DIR] [-j N]

The boards are the JieLi ones in firmware/boards.json (their profiles in boards/); the files are named as in a
release (tools/ci/firmware_files.py): openipixelcolor-<version>-jieli-<w>x<h>.ufw.

Needs (see README.md): JieLi's Linux toolchain (default ~/jieli/toolchain) and a clone of
https://github.com/Jieli-Tech/fw-AC63_BT_SDK at SDK_COMMIT (default ~/jieli/fw-AC63_BT_SDK). The build works in
that clone: it applies sdk.patch (the SDK's settings this panel needs), links this repository into it as
apps/oipc, and runs the SDK's own Makefile for the AC635N ("br23") with the source list changed: the SDK
example's Bluetooth server (ble_trans.c) is replaced by ours, and the app (firmware/src/app) and the JieLi
platform layer (firmware-jieli/src) are added. A board can add SDK sources (EXTRA) and defines (BOARD_DEFINES).
"""
import argparse
import hashlib
import json
import os
import re
import resource
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(HERE, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import firmware_files  # noqa: E402
import ufw_check  # noqa: E402
import ufw_pack  # noqa: E402

SDK_COMMIT = "fdc018de81629e21e594d677cf05f87d288be0f0"
BOARD_DIR = "apps/spp_and_le/board/br23"            # AC635N
UP = "../../../.."                                    # from BOARD_DIR to the SDK root (the Makefile's ROOT_PREFIX)
REPLACED = [f"{UP}/apps/spp_and_le/examples/trans_data/ble_trans.c"]
EXTRA = {24: [f"{UP}/cpu/br23/pap.c"], 29: [f"{UP}/cpu/br23/pap.c"]}               # SDK drivers a board needs that the example doesn't build
# the 192 x 32's Bluetooth is a separate chip (src/port_btchip.c): the SDK's own stack isn't started (sdk.patch),
# and JieLi's UART update (apps/common/update/uart_update.c, slave) is built in for the chip to hand over to
BOARD_DEFINES = {29: ["-DOIPC_NO_BT_STACK", "-DUSER_UART_UPDATE_ENABLE=1"]}
APP_SKIP = {"app_port.c", "ota.c"}                    # the other boards' platform pieces
BOARDS = {b["board"]: b for b in firmware_files.ALL_BOARDS if b["chip"] == "jieli"}   # also those not released
MIN_HEAP = 48 * 1024                                  # RAM left for JieLi's system and Bluetooth (heap)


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
        if subprocess.run(["git", "-C", sdk, "apply", "--check", patch], capture_output=True).returncode:
            # an older sdk.patch is in: put the files this one changes back first
            files = re.findall(r"^diff --git a/(\S+)", open(patch, encoding="utf-8").read(), re.M)
            run(["git", "-C", sdk, "checkout", "--", *files])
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


def ram_left(sdk):
    """(bytes the program's data takes, bytes left for the heap) from the linker's map"""
    sym = {}
    for line in open(os.path.join(sdk, "cpu", "br23", "tools", "sdk.map"), encoding="utf-8", errors="replace"):
        m = re.match(r"\s+0x([0-9a-f]+)\s+(RAM_USED|_HEAP_END) = ", line)
        if m:
            sym[m.group(2)] = int(m.group(1), 16)
    return sym["RAM_USED"], sym["_HEAP_END"] - sym["RAM_USED"]


def build(a, sdk, tc, b):
    tool_dir = os.path.join(tc, "pi32v2", "bin")
    objs = f"objs_oipc_{b['board']}"                    # one per board: the flags differ
    have = make_var(sdk, tc, "c_SRC_FILES")
    src = [f for f in have if f not in REPLACED] + [f for f in EXTRA.get(b["family"], []) if f not in have] + sources()
    includes = [f"-I{UP}/apps/oipc/firmware/src", f"-I{UP}/apps/oipc/firmware-jieli/src"] + make_var(sdk, tc, "INCLUDES")
    defines = (make_var(sdk, tc, "DEFINES") + [f"-DBOARD_FAMILY={b['family']}", f"-DFW_VERSION={a.version}"]
               + BOARD_DEFINES.get(b["family"], []))
    defines.append("-DOIPC_EXPERIMENTAL_OTA_ERASE")
    objs += "_ota_experiment"
    if a.recovery_template:
        defines.append("-DOIPC_RECOVERY_TEMPLATE")
        objs += "_template"
    flags = make_var(sdk, tc, "LFLAGS")
    archive = f"{UP}/cpu/br23/liba/update.a"
    if flags.count(archive) != 1:
        sys.exit("unexpected SDK linker flags: can't substitute update.a")
    flags[flags.index(archive)] = str(a.experimental_archive)
    extra = ["LFLAGS=" + " ".join(flags)]
    if a.clean:
        shutil.rmtree(os.path.join(sdk, BOARD_DIR, objs), ignore_errors=True)
    elf = os.path.join(sdk, "cpu", "br23", "tools", "sdk.elf")
    if os.path.exists(elf):
        os.remove(elf)                                  # shared by the boards: make would keep another board's
    run(["make", "-C", os.path.join(sdk, BOARD_DIR), f"-j{a.j}", f"TOOL_DIR={tool_dir}", f"BUILD_DIR={objs}",
         "RUN_POST_SCRIPT=true", "c_SRC_FILES=" + " ".join(src), "INCLUDES=" + " ".join(includes),
         "DEFINES=" + " ".join(defines), *extra])

    used, heap = ram_left(sdk)
    print(f"{b['board']} ({b['panel']}): RAM {used // 1024} KiB used, {heap // 1024} KiB left for the system")
    if heap < MIN_HEAP:
        sys.exit(f"too little RAM left: {heap} bytes, at least {MIN_HEAP} needed")

    os.makedirs(a.out, exist_ok=True)
    parts = []
    for sec in (".text", ".data"):
        p = os.path.join(a.out, f"app{sec}.bin")
        run([os.path.join(tool_dir, "objcopy"), "-O", "binary", "-j", sec, elf, p])
        with open(p, "rb") as f:
            parts.append(f.read())
        os.remove(p)
    app = b"".join(parts)
    with open(os.path.join(a.out, f"app-{b['board']}.bin"), "wb") as f:
        f.write(app)

    board = ufw_pack.load_board(os.path.join(HERE, "boards", b["board"]))
    ufw = ufw_pack.build_ufw(board, ufw_pack.sdk_parts(os.path.join(sdk, "cpu", "br23", "tools"), app))
    name = os.path.join(a.out, ("RECOVERY-TEMPLATE-" if a.recovery_template else "") +
                        firmware_files.name(a.version, b))
    with open(name, "wb") as f:
        f.write(ufw)
    got, _ = ufw_check.check(board, ufw)
    if got != app:
        sys.exit("the packed file doesn't hold the app that was built")
    if a.recovery_template:
        from ota_recovery_generate import padding_manifest
        manifest = padding_manifest(app, ufw, b["board"])
        with open(name + ".padding.json", "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")
        print(f"recovery template padding: {manifest['padding']}")
    print(f"app.bin {len(app)} bytes (.text {len(parts[0])}, .data {len(parts[1])})")
    print(f"{name}: {len(ufw)} bytes, checked")


def main():
    home = os.path.expanduser("~")
    ap = argparse.ArgumentParser(description="Build openipixelcolor for the JieLi panels.")
    ap.add_argument("--sdk", default=os.path.join(home, "jieli", "fw-AC63_BT_SDK"))
    ap.add_argument("--toolchain", default=os.path.join(home, "jieli", "toolchain"))
    ap.add_argument("--board", default="all", choices=["all", *sorted(BOARDS)])
    ap.add_argument("--version", type=int, default=100)
    ap.add_argument("--out", default=os.path.join(HERE, "build"))
    ap.add_argument("-j", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--clean", action="store_true", help="build every file again (the CI does)")
    ap.add_argument("--recovery-template", action="store_true",
                    help="lab-only separate UFW template with reserved CRC tuning bytes")
    a = ap.parse_args()
    if a.recovery_template and os.path.realpath(a.out) == os.path.realpath(os.path.join(HERE, "build")):
        ap.error("recovery templates require a separate --out directory")
    sdk, tc = os.path.abspath(a.sdk), os.path.abspath(a.toolchain)
    prepare_sdk(sdk)
    from patch_ota_experiment import build_archive
    print("WARNING: experimental JieLi OTA fix; hardware validation and legacy recovery pending")
    a.experimental_archive = build_archive(sdk, os.path.join(tc, "pi32v2", "bin"),
                                           os.path.join(a.out, "update_experiment.a"))
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)   # the linker opens many files (JieLi's README)
    resource.setrlimit(resource.RLIMIT_NOFILE, (min(8192, hard), hard))
    os.makedirs(a.out, exist_ok=True)
    for name in sorted(BOARDS) if a.board == "all" else [a.board]:
        build(a, sdk, tc, BOARDS[name])


if __name__ == "__main__":
    main()
