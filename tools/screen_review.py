#!/usr/bin/env python3
"""screen_review - show the PlayNav screen in the emulator for a set of states, all on one picture.

Emulator only. The screen text of every case is made by the daemon's own formatter (src/pn_nav.c, host build),
written to /dev/shmem/playnav/screen.txt in the guest, and the app is asked to open its screen (nbte_dev.hpp). The
daemon is on hold meanwhile, so it does not replace the text.

  screen_review.py                 the sheet in work/playnav-screen.png
  screen_review.py --out FILE.png
  screen_review.py --check GOLDEN.png   compare with an earlier sheet; exit status 1 and the new one in work/
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte.emu import screens                                                # noqa: E402

STATE = "/dev/shmem/playnav"
# name, then the arguments of tests/core_host.c screen: enabled, target, seconds since the phone's last bytes,
# guidance messages, sent, failed, last result, media list on, track title, queue index, queue count
# [, arrow index, distance, unit, road, shown]
CASES = [
    ("no phone data yet", (1, "both", -1, 0, 0, 0, "", 0, "", -1, 0)),
    ("phone connected, no route", (1, "both", 2, 0, 0, 0, "", 1, "", -1, 0)),
    ("guidance, hint shown", (1, "both", 0, 14, 12, 0, "Display answered (distance)", 1, "Blue Monday", 1, 4, 2, "150", "m", "Main Street", 1)),
    ("long road name, U-turn", (1, "cluster", 1, 230, 187, 2, "Display answered (arrow)", 1,
                                "Enjoy the Silence - Remastered Single Version", 11, 120, 5, "1.2", "km",
                                "Rue du Faubourg Saint-Honore", 1)),
    ("display does not answer", (1, "both", 0, 40, 3, 9, "Display: no answer", 0, "Autobahn", 0, 4, 4, "80", "m", "", 0)),
    ("switched off", (0, "both", 0, 40, 12, 0, "Display answered (hide)", 0, "", -1, 0, 3, "600", "m", "A 5", 0)),
    ("phone went silent", (1, "hud", 75, 40, 13, 0, "Display answered (hide)", 1, "Autobahn", -1, 0, 0, "300", "m", "", 0)),
]


def build_formatter(folder):
    out = os.path.join(folder, "core_host")
    sources = [os.path.join(APP, path) for path in ("tests/core_host.c", "src/pn_iap2.c", "src/pn_nav.c", "src/pn_layout.c", "src/pn_list.c")]
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-I", os.path.join(APP, "vendor", "nbte", "c"),
                    "-I", os.path.join(APP, "src"), *sources, "-o", out], check=True)
    return out


def main(argv):
    with tempfile.TemporaryDirectory() as folder:
        formatter = build_formatter(folder)
        texts = [(name, subprocess.run([formatter, "screen", *[str(word) for word in arguments]], check=True,
                                       stdout=subprocess.PIPE).stdout.decode())
                 for name, arguments in CASES]
    screens.text_review_main(argv, STATE, texts, "playnav-screen", os.path.join(ROOT, "work"))


if __name__ == "__main__":
    main(sys.argv[1:])
