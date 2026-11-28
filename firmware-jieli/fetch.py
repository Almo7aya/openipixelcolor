#!/usr/bin/env python3
"""Get what build.py needs, at the versions it was made with: JieLi's Linux toolchain and JieLi's AC63 SDK.

usage: python3 -I fetch.py <dir>        -> <dir>/toolchain, <dir>/fw-AC63_BT_SDK (skipped when already there)

Neither is part of this repository. The toolchain is checked against its SHA-256, the SDK is the commit
build.py names (SDK_COMMIT).
"""
import hashlib
import os
import subprocess
import sys
import tarfile
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build import SDK_COMMIT  # noqa: E402

TOOLCHAIN_URL = "https://jl-update.oss-cn-shenzhen.aliyuncs.com/jieli-linux-toolchains-20260730.1.tar.xz"
TOOLCHAIN_SHA256 = "a1545cddbc451a06bac43eb5cd96d831470c42a97c5c0b1f98879a20fc7647bd"
SDK_URL = "https://github.com/Jieli-Tech/fw-AC63_BT_SDK.git"


def toolchain(dest):
    if os.path.exists(os.path.join(dest, "pi32v2", "bin", "clang")):
        print(f"toolchain: {dest} (already there)")
        return
    tmp = dest + ".tar.xz"
    print(f"toolchain: downloading {TOOLCHAIN_URL}")
    urllib.request.urlretrieve(TOOLCHAIN_URL, tmp)
    with open(tmp, "rb") as f:
        got = hashlib.sha256(f.read()).hexdigest()
    if got != TOOLCHAIN_SHA256:
        os.remove(tmp)
        sys.exit(f"toolchain: SHA-256 {got}, expected {TOOLCHAIN_SHA256}")
    os.makedirs(dest, exist_ok=True)
    with tarfile.open(tmp) as t:
        for m in t.getmembers():                    # strip the top folder; nothing may land outside dest
            parts = m.name.split("/", 1)
            if len(parts) < 2 or not parts[1] or ".." in parts[1].split("/") or parts[1].startswith("/"):
                continue
            m.name = parts[1]
            t.extract(m, dest)
    os.remove(tmp)
    print(f"toolchain: {dest}")


def sdk(dest):
    if os.path.isdir(os.path.join(dest, ".git")):
        print(f"SDK: {dest} (already there)")
        return
    os.makedirs(dest, exist_ok=True)
    for cmd in (["git", "init", "-q"], ["git", "remote", "add", "origin", SDK_URL],
                ["git", "fetch", "-q", "--depth", "1", "origin", SDK_COMMIT], ["git", "checkout", "-q", "FETCH_HEAD"]):
        subprocess.run(cmd, cwd=dest, check=True)
    print(f"SDK: {dest} at {SDK_COMMIT}")


if __name__ == "__main__":
    base = os.path.abspath(sys.argv[1])
    os.makedirs(base, exist_ok=True)                 # the download lands next to the toolchain's folder
    toolchain(os.path.join(base, "toolchain"))
    sdk(os.path.join(base, "fw-AC63_BT_SDK"))
