"""Serve the panel control page on http://localhost:8321 and open it.
Web Bluetooth needs a secure context; http://localhost counts as one. Use Chrome or Edge.
The page can also install the latest local build: /local-build/fw.ota.bin is firmware/build/fw.ota.bin,
/local-build/jieli-<w>x<h>.ufw the newest .ufw for that JieLi panel in firmware-jieli/build.

usage: python serve.py [--port 8321] [--no-browser]
"""
import argparse
import functools
import http.server
import os
import re
import threading
import webbrowser

ap = argparse.ArgumentParser()
ap.add_argument("--port", type=int, default=8321)
ap.add_argument("--no-browser", action="store_true", help="don't open a browser tab")
a = ap.parse_args()

here = os.path.dirname(os.path.abspath(__file__))
build = os.path.normpath(os.path.join(here, "..", "firmware", "build"))
jieli_build = os.path.normpath(os.path.join(here, "..", "firmware-jieli", "build"))


def newest_ufw(panel):
    try:
        files = [os.path.join(jieli_build, f) for f in os.listdir(jieli_build) if f.endswith(f"-jieli-{panel}.ufw")]
    except OSError:
        files = []
    return max(files, key=os.path.getmtime) if files else os.path.join(jieli_build, "none.ufw")


class Handler(http.server.SimpleHTTPRequestHandler):
    def translate_path(self, path):
        clean = path.split("?", 1)[0].split("#", 1)[0]
        if clean == "/local-build/fw.ota.bin":         # only these files from outside webui/
            return os.path.join(build, "fw.ota.bin")
        m = re.fullmatch(r"/local-build/jieli-(\d+x\d+)\.ufw", clean)
        if m:
            return newest_ufw(m.group(1))
        return super().translate_path(path)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")  # always the current page and build
        super().end_headers()


handler = functools.partial(Handler, directory=here)
server = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), handler)
url = f"http://localhost:{a.port}/"
print(f"Panel control: {url}  (Ctrl+C to stop)", flush=True)
if not a.no_browser:
    threading.Timer(0.5, lambda: webbrowser.open(url)).start()
try:
    server.serve_forever()
except KeyboardInterrupt:
    pass
