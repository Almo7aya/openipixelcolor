"""The firmware files of a release: one per board (firmware/boards.json).

  python tools/ci/firmware_files.py collect <version> <dist>    copy each board's build into dist/ with its name
  python tools/ci/firmware_files.py notes <version>             the release notes' list of files (Markdown)
  python tools/ci/firmware_files.py latest <fw_dir> <out.json> <tag> <release_url>
                                                                firmware/latest.json for the web app

File names: openipixelcolor-<version>-<chip>-<w>x<h>.ota.bin (update file) and .bin (raw image), with -v<family>
after the size where boards share chip and size (openipixelcolor-108-mvsilicon-32x32-v3.ota.bin,
openipixelcolor-108-jieli-48x24.ufw). JieLi boards (firmware-jieli) have a .ufw update file and no raw image.
Releases up to 106 had one file, openipixelcolor-<version>.ota.bin: the 32 x 32 panel, family 3 (latest reads
it too: the web page is published with the latest release's files when nothing new is released).
"""
import datetime
import json
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ALL_BOARDS = json.load(open(os.path.join(ROOT, "firmware", "boards.json"), encoding="utf-8"))["boards"]
BOARDS = [b for b in ALL_BOARDS if b.get("release", True)]           # what a release publishes
DISCLAIMER = ("Only the boards marked tested have been tried on a real panel. Installing a build for an untested "
              "panel is at your own risk: it was made from what that panel's own firmware does, and if it doesn't "
              "start, the panel may not be recoverable without a programmer.")


def jieli(b):
    return b["chip"] == "jieli"


def tag(b):
    """chip and panel size, and the family where other boards share both: mvsilicon-32x32-v3, jieli-48x24"""
    twins = sum(1 for x in ALL_BOARDS if x["chip"] == b["chip"] and x["panel"] == b["panel"])
    return f"{b['chip']}-{b['panel']}" + (f"-v{b['family']}" if twins > 1 else "")


def name(version, b, ext=None):
    if ext is None:
        ext = ".ufw" if jieli(b) else ".ota.bin"
    return f"openipixelcolor-{version}-{tag(b)}{ext}"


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


CHIP = {"mvsilicon": "MVSilicon", "jieli": "JieLi"}


def notes(version):
    print("| Panel | Chip | Firmware family | Update file | Tested |")
    print("|---|---|---|---|---|")
    for b in BOARDS:
        w, h = b["panel"].split("x")
        print(f"| {w} × {h} | {CHIP[b['chip']]} | {b['family']} | `{name(version, b)}` | {'yes' if b['tested'] else 'no'} |")
    print()
    print(DISCLAIMER)
    print()
    print("The firmware family is the major number the panel's stock firmware reports (3.17 is family 3). "
          "64 × 64 panels show the 32 × 32 picture at twice the size; the JieLi panels draw at their own size. "
          "The web app picks the right file.")


def release_file(version, b, present):
    """the board's update file among a release's files, by today's name or the one file of releases up to 106"""
    for f in (name(version, b), f"openipixelcolor-{version}.ota.bin" if b["family"] == 3 else None):
        if f in present:
            return f
    return None


def latest(fw_dir, out, tag_, release):
    version = tag_.lstrip("v").split("-")[0]
    present = set(os.listdir(fw_dir))
    files = {b["family"]: release_file(version, b, present) for b in BOARDS}
    boards = [{**b, "file": files[b["family"]], "size": os.path.getsize(os.path.join(fw_dir, files[b["family"]]))}
              for b in BOARDS if files[b["family"]]]
    main = next((b for b in boards if b["family"] == 3), None)
    if not main:
        sys.exit("no update file for the 32 x 32 panel (family 3)")
    j = {"version": version, "tag": tag_, "file": main["file"], "size": main["size"],
         "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "release": release,
         "boards": boards}
    json.dump(j, open(out, "w", encoding="utf-8"), separators=(",", ":"))
    print(json.dumps(j, indent=1))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    cmd, args = sys.argv[1], sys.argv[2:]
    {"collect": collect, "notes": notes, "latest": latest}[cmd](*args)
