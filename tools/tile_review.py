#!/usr/bin/env python3
"""tile_review - show PlayNav's "CarPlay route" main-menu tile with fake hints and put the results on one picture.

Emulator only. The HMI must show the main menu with the tile visible (the "CarPlay route" pad chosen in Options >
Contents of main menu; Deck > Widget tile may have moved it to another home tile). For every case the tool writes
/dev/shmem/playnav/tile.txt in the guest the way playnav-qnx does, waits until a tile changes and crops that tile.
playnav-qnx writes tile.txt again only when its hint changes, so without a CarPlay route a case stays on screen.

  tile_review.py pictures          one tile per picture (every arrow, roundabout, camera, no route)
  tile_review.py set PICTURE TEXT  one tile, left on screen; the picture is the tile alone
  tile_review.py bring             put the tile on screen: scroll the main menu to it, or pick the pad in
                                   Options > Contents of main menu. Run it once after an emulator restart.
  options: --out FILE.png (default work/playnav-tile-<command>.png)
           --check GOLDEN.png   pictures: compare the sheet with an earlier one instead of replacing it

The sheet is filled row by row, 4 tiles per row, in the order printed.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte.emu import tiles                                                  # noqa: E402

PICTURE_CASES = [("straight", "800 m  Main St"), ("slight_right", "350 m  Long Avenue"), ("right", "150 m"),
                 ("slight_left", "1.2 km  Ring Rd"), ("left", "50 m  Elm St"), ("uturn", "400 m"),
                 ("keep_left", "600 m  A3"), ("exit_right", "1.5 km  Exit 12"), ("arrive", "20 m"),
                 ("roundabout", "300 m  A3"), ("camera", "500 m"), ("none", "No route")]
PROBES = [("right", "999 m  Probe"), ("left", "1 m  Probe")]
PAD_ENTRY_HINT = 5                      # the pad's entry in Options > Contents of main menu; only a first guess
ARROW_BOX = (120, 60, 280, 200)         # where the large picture of the 395 x 462 Not_Pad tile is drawn
LIT = 160                               # a white arrow pixel; the tile background stays far below


def write_tile(guest, case):
    """Writes tile.txt with built-in echo only (no printf on the head unit, no rename over a /dev/shmem file)."""
    picture, text = case
    guest.run("{ echo '%s'; echo '%s'; } > /dev/shmem/playnav/tile.txt" % (picture, text.replace("'", "")))


def is_route_tile(tile):
    """True for a tile with a bright picture where the Not_Pad picture goes."""
    width, _, pixels = tile
    left, top, right, bottom = ARROW_BOX
    return sum(1 for y in range(top, bottom, 4) for x in range(left, right, 4)
               if min(pixels[(y * width + x) * 3:(y * width + x) * 3 + 3]) > LIT) > 20


def option(argv, name):
    """(value, argv without the option) for '--name VALUE', or (None, argv)."""
    if name not in argv:
        return None, argv
    at = argv.index(name)
    return os.path.abspath(argv[at + 1]), argv[:at] + argv[at + 2:]


def main(argv):
    """Runs one command of the usage above."""
    if not argv or argv[0] not in ("pictures", "set", "bring") or (argv[0] == "set" and len(argv) < 3):
        sys.exit(__doc__)
    work = os.path.join(ROOT, "work")
    if argv[0] == "bring":
        tiles.bring(write_tile, PROBES, accept=is_route_tile, hint=PAD_ENTRY_HINT, scratch_root=work)
        return
    out, argv = option(argv, "--out")
    golden, argv = option(argv, "--check")
    out = out or os.path.join(work, "playnav-tile-%s%s.png" % (argv[0], ".new" if golden else ""))
    if argv[0] == "set":
        tiles.show((argv[1], " ".join(argv[2:])), write_tile, out, scratch_root=work)
        return
    tiles.review(PICTURE_CASES, write_tile, out, golden=golden, scratch_root=work)


if __name__ == "__main__":
    main(sys.argv[1:])
