#!/usr/bin/env python3
"""media_review - the whole media list path in the emulator, on one picture.

Emulator only. Restarts the PlayNav daemon in the guest with media=on, appends now playing updates of a phone
walking through a play queue to the daemon's stream file, and after each one keeps what the display shows: the
daemon decodes the update and runs hudsend, which hosts FBlock 0xCA and sends the list to the cluster. The daemon
is put back to its default (media off) afterwards.

  media_review.py                       the sheet in work/playnav-media.png
  media_review.py --out FILE.png
  media_review.py --check GOLDEN.png    compare with an earlier sheet; exit status 1 and the new one in work/
  media_review.py --display cluster     the display to keep (default hud: the 6WB draws the list on one display,
                                        the HUD while it is switched on - docs/media-list-carplay-cluster.md)
"""
import os
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte import iap2                                                       # noqa: E402
from nbte.emu import frames, guest, screens, tiles                          # noqa: E402

STATE = "/dev/shmem/playnav"
PLUGIN = "/var/opt/hmi/data/ID5/Plugins/PlayNav"
DRAW_S = 4                               # daemon poll, hudsend and the cluster's redraw are over by then
# what the phone plays, as rows of iap2.DEMO_QUEUE: alone, with the one before, again, then between two known
ORDER = (0, 1, 2, 1)


def restart_daemon():
    guest.ssh("%s/playnav-qnx stop; rm -f %s/stream; (trap '' HUP; %s/playnav-qnx serve --dir %s > /dev/null 2>&1 &)"
              % (PLUGIN, STATE, PLUGIN, PLUGIN), capture=True)
    time.sleep(2)


def put(scratch, data, remote):
    local = os.path.join(scratch, "upload")
    with open(local, "wb") as out:
        out.write(data)
    guest.upload(local, remote)


def main(argv):
    work = os.path.join(ROOT, "work")
    os.makedirs(work, exist_ok=True)
    out, golden = screens.review_files(argv, "playnav-media", work)
    display = argv[argv.index("--display") + 1] if "--display" in argv else "hud"
    pictures = []
    with tempfile.TemporaryDirectory(dir=work) as scratch:
        put(scratch, b"media=on\n", PLUGIN + "/playnav.conf")
        restart_daemon()
        try:
            for sequence, row in enumerate(ORDER):
                title, artist = iap2.DEMO_QUEUE[row]
                message = iap2.now_playing_message(title, artist, row, len(iap2.DEMO_QUEUE), iap2.PLAYING)
                put(scratch, iap2.link_packet(message, sequence), STATE + "/chunk")
                guest.ssh("cat %s/chunk >> %s/stream" % (STATE, STATE), capture=True)
                time.sleep(DRAW_S)
                width, height, pixels, _mode = frames.grab(display)
                pictures.append((width, height, pixels))
                print("%2d  %s" % (sequence + 1, title))
        finally:
            guest.ssh("rm -f %s/playnav.conf %s/chunk %s/media" % (PLUGIN, STATE, STATE), capture=True)
            restart_daemon()                                                # stopping also clears the list
    if golden:
        tiles.check(screens.column(pictures), golden, out)
    else:
        tiles.save(out, screens.column(pictures))


if __name__ == "__main__":
    main(sys.argv[1:])
