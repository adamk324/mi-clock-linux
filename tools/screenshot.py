#!/usr/bin/env python3
"""Save what the clock's screen shows, over USB:   python tools/screenshot.py out.png"""
import base64
import gzip
import os
import re
import subprocess
import sys

from qemu_test import H, W, save_png

here = os.path.dirname(os.path.abspath(__file__))
for attempt in range(5):        # the serial link sometimes loses data; gzip notices
    r = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                        os.path.join(here, "clock.ps1"), "gzip -c /dev/fb0 | base64; echo ==="],
                       capture_output=True, text=True, errors="replace")
    text = r.stdout.split("===")[0]
    try:
        fb = gzip.decompress(base64.b64decode("".join(re.findall(r"^[A-Za-z0-9+/=]+\s*$", text, re.M))))
        break
    except (OSError, EOFError, ValueError):
        continue
else:
    raise SystemExit("no complete picture from the clock")
save_png(sys.argv[1], fb[:W * H * 4])
