"""The firmware files of a release: one per board (firmware/boards.json).

  python tools/ci/firmware_files.py collect <version> <dist>    copy each board's build into dist/ with its name
  python tools/ci/firmware_files.py notes <version>             the release notes' list of files (Markdown)
  python tools/ci/firmware_files.py latest <fw_dir> <out.json> <tag> <release_url>
                                                                firmware/latest.json for the web app

File names: openipixelcolor-<version>-family<f>-<w>x<h>.ota.bin (update file) and .bin (raw image); for JieLi
boards (firmware-jieli) the update file is a .ufw and there is no raw image. Releases before boards had one file,
openipixelcolor-<version>.ota.bin: that is the 32 x 32 panel, family 3.
"""
import datetime
import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BOARDS = json.load(open(os.path.join(ROOT, "firmware", "boards.json"), encoding="utf-8"))["boards"]
DISCLAIMER = ("Only the boards marked tested have been tried on a real panel. Installing a build for an untested "
              "panel is at your own risk: it was made from what that panel's own firmware does, and if it doesn't "
              "start, the panel may not be recoverable without a programmer.")


def jieli(b):
    return b.get("chip", "mvsilicon") == "jieli"


def name(version, b, ext=None):
    if ext is None:
        ext = ".ufw" if jieli(b) else ".ota.bin"
    return f"openipixelcolor-{version}-family{b['family']}-{b['panel']}{ext}"


def build_dir(b):
    if jieli(b):
        return os.path.join(ROOT, "firmware-jieli", "build")
    return os.path.join(ROOT, "firmware", "build" if b["family"] == 3 else f"build/f{b['family']}")


def collect(version, dist):
    os.makedirs(dist, exist_ok=True)
    for b in BOARDS:
        files = ((name(version, b), name(version, b)),) if jieli(b) else \
            (("fw.ota.bin", name(version, b, ".ota.bin")), ("fw.bin", name(version, b, ".bin")))
        for src, dst in files:
            shutil.copyfile(os.path.join(build_dir(b), src), os.path.join(dist, dst))
            print(dst)


def notes(version):
    print("| Panel | Firmware family | Update file | Tested |")
    print("|---|---|---|---|")
    for b in BOARDS:
        w, h = b["panel"].split("x")
        print(f"| {w} × {h} | {b['family']} | `{name(version, b)}` | {'yes' if b['tested'] else 'no'} |")
    print()
    print(DISCLAIMER)
    print()
    print("The firmware family is the major number the panel's stock firmware reports (3.17 is family 3). "
          "64 × 64 panels show the 32 × 32 picture at twice the size, the 48 × 24 panel at 24 × 24 in the middle. "
          "The web app picks the right file.")


def latest(fw_dir, out, tag, release):
    version = tag.lstrip("v").split("-")[0]
    files = {}
    for f in sorted(os.listdir(fw_dir)):
        m = re.fullmatch(r"openipixelcolor-[\d.]+(?:-family(\d+)-\d+x\d+)?\.(?:ota\.bin|ufw)", f)
        if m:
            files[int(m.group(1) or 3)] = f
    boards = []
    for b in BOARDS:
        if b["family"] in files:
            f = files[b["family"]]
            boards.append({**b, "file": f, "size": os.path.getsize(os.path.join(fw_dir, f))})
    if 3 not in files:
        sys.exit("no update file for the 32 x 32 panel (family 3)")
    j = {"version": version, "tag": tag, "file": files[3], "size": os.path.getsize(os.path.join(fw_dir, files[3])),
         "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "release": release,
         "boards": boards}
    json.dump(j, open(out, "w", encoding="utf-8"), separators=(",", ":"))
    print(json.dumps(j, indent=1))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    cmd, args = sys.argv[1], sys.argv[2:]
    {"collect": collect, "notes": notes, "latest": latest}[cmd](*args)
