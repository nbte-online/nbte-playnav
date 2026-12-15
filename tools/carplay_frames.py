#!/usr/bin/env python3
"""Real Waze frames on a Mac: grab Apple's CarPlay Simulator window and read each frame with PlayNav's recognizer.

CarPlay Simulator (Additional Tools for Xcode, Hardware folder) makes the Mac a CarPlay head unit for an iPhone on
a cable. Set its display to the widest one there is (the head unit's screen is 1440x540, 8:3), start a route in
Waze on the phone, then:

    tools/carplay_frames.py list                       the simulator's windows (id, size)
    tools/carplay_frames.py grab [--every 1] [--count 0] [--crop X,Y,W,H] [--out DIR]
                                                       a frame every N s (0 = until Ctrl-C) as PPM in DIR,
                                                       each read at once: "card ..." or "none"
    tools/carplay_frames.py read DIR                   read the frames in DIR again (after a change of pn_waze.c)

Frames go to local/waze-frames/<date-time>/ by default: local/ is not in git. They show Waze's own interface:
keep them there, never in the repo or the public copies. The terminal needs Screen Recording (System Settings,
Privacy & Security) to grab another app's window.

Only the Python standard library: screencapture writes a PNG, decoded here (8-bit RGB/RGBA, not interlaced).
The recognizer is build/waze_host (built here when missing or older than its sources).
"""
import argparse
import datetime
import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(APP))
HOST = os.path.join(APP, "build", "waze_host")
SOURCES = ["tests/waze_host.c", "src/pn_waze.c", "src/pn_waze.h", "src/pn_glyphs.h"]
OWNER = "CarPlay Simulator"
WINDOWS_JS = """
ObjC.import("CoreGraphics");
var list = ObjC.deepUnwrap(ObjC.castRefToObject(
    $.CGWindowListCopyWindowInfo($.kCGWindowListOptionAll, 0)));
JSON.stringify(list.map(function (w) {
    return {id: w.kCGWindowNumber, owner: w.kCGWindowOwnerName, name: w.kCGWindowName || "",
            layer: w.kCGWindowLayer, bounds: w.kCGWindowBounds};
}));
"""


def windows():
    """The CarPlay Simulator's session windows, largest first (screencapture -l takes them on any Space too)."""
    out = subprocess.run(["osascript", "-l", "JavaScript", "-e", WINDOWS_JS], check=True,
                         stdout=subprocess.PIPE).stdout.decode()
    found = [w for w in json.loads(out) if w.get("owner") == OWNER and w["layer"] == 0 and w["bounds"]["Height"] > 100
             and "Settings" not in w["name"]]
    return sorted(found, key=lambda w: -w["bounds"]["Width"] * w["bounds"]["Height"])


def decode_png(data):
    """(width, height, rgb bytes) of an 8-bit RGB or RGBA PNG."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    at, idat, header = 8, [], None
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        at += 12 + length
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat.append(body)
        elif kind == b"IEND":
            break
    width, height, depth, color, _, _, interlace = header
    if depth != 8 or color not in (2, 6) or interlace:
        raise ValueError("PNG kind %d/%d/%d not handled" % (depth, color, interlace))
    channels = 4 if color == 6 else 3
    raw, stride = zlib.decompress(b"".join(idat)), width * channels
    pixels, previous = bytearray(), bytearray(stride)
    for y in range(height):
        kind, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if kind == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 255
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 255
        elif kind == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 255
        elif kind == 4:
            for i in range(stride):
                a = line[i - channels] if i >= channels else 0
                b, c = previous[i], previous[i - channels] if i >= channels else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        pixels += line
        previous = line
    if channels == 4:
        rgb = bytearray(width * height * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = pixels[0::4], pixels[1::4], pixels[2::4]
        pixels = rgb
    return width, height, bytes(pixels)


def content_box(width, height, rgb):
    """The CarPlay screen inside the simulator's window: the largest block of rows, then of columns, where most
    pixels differ from the window's dark frame (title bar, toolbar and the knob panel below are that colour)."""
    frame = rgb[(height // 2 * width + 2) * 3:(height // 2 * width + 2) * 3 + 3]

    def differs(offset):
        return sum(abs(rgb[offset + i] - frame[i]) for i in range(3)) > 24

    def longest(flags):
        """(start, end) of the longest run of True flags."""
        best, start = (0, 0), None
        for i, flag in enumerate(flags + [False]):
            if flag and start is None:
                start = i
            elif not flag and start is not None:
                if i - start > best[1] - best[0]:
                    best = (start, i)
                start = None
        return best

    step = 4
    rows = [sum(differs((y * width + x) * 3) for x in range(0, width, step)) * step > width * 0.6
            for y in range(height)]
    top, bottom = longest(rows)
    columns = [sum(differs((y * width + x) * 3) for y in range(top, bottom, step)) * step > (bottom - top) * 0.6
               for x in range(width)]
    left, right = longest(columns)
    return left, top, right - left, bottom - top


def crop(width, rgb, box):
    x, y, w, h = box
    return b"".join(rgb[((y + i) * width + x) * 3:((y + i) * width + x + w) * 3] for i in range(h))


def write_ppm(path, width, height, rgb):
    with open(path + ".tmp", "wb") as out:
        out.write(b"P6\n%d %d\n255\n" % (width, height) + rgb)
    os.replace(path + ".tmp", path)


def ensure_host():
    """Build the host-side Waze frame reader unless it is newer than its sources."""
    newest = max(os.path.getmtime(os.path.join(APP, source)) for source in SOURCES)
    if os.path.exists(HOST) and os.path.getmtime(HOST) >= newest:
        return
    os.makedirs(os.path.dirname(HOST), exist_ok=True)
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-O2", "-I",
                    os.path.join(APP, "vendor", "nbte", "c"), "-I", os.path.join(APP, "src"),
                    os.path.join(APP, "tests", "waze_host.c"), os.path.join(APP, "src", "pn_waze.c"), "-o", HOST],
                   check=True)


def read_frame(path):
    with open(path, "rb") as frame:
        return subprocess.run([HOST, "read"], stdin=frame, stdout=subprocess.PIPE).stdout.decode().strip()


def cmd_list(_):
    """Print the windows of the CarPlay simulator; 1 when there are none."""
    found = windows()
    if not found:
        print("no %s window on screen (is it running, is the window open?)" % OWNER)
        return 1
    for w in found:
        b = w["bounds"]
        print("%d  %dx%d at %d,%d  %s" % (w["id"], b["Width"], b["Height"], b["X"], b["Y"], w["name"]))
    return 0


def cmd_grab(args):
    """Capture the simulator window to numbered frame files until stopped or the count is reached."""
    ensure_host()
    found = windows()
    if not found:
        print("no %s window on screen" % OWNER)
        return 1
    window = found[0]["id"]
    out = args.out or os.path.join(ROOT, "local", "waze-frames", datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
    os.makedirs(out, exist_ok=True)
    box = tuple(int(v) for v in args.crop.split(",")) if args.crop else None
    print("window %d -> %s" % (window, out))
    shot = os.path.join(tempfile.mkdtemp(prefix="carplay-"), "shot.png")
    number = 0
    try:
        while not args.count or number < args.count:
            started = time.time()
            if subprocess.run(["screencapture", "-x", "-o", "-l", str(window), "-t", "png", shot]).returncode:
                print("screencapture failed: Screen Recording allowed for this terminal?")
                return 1
            with open(shot, "rb") as png:
                width, height, rgb = decode_png(png.read())
            frame_box = box or content_box(width, height, rgb)
            number += 1
            path = os.path.join(out, "frame-%05d.ppm" % number)
            write_ppm(path, frame_box[2], frame_box[3], crop(width, rgb, frame_box))
            print("%s %dx%d  %s" % (os.path.basename(path), frame_box[2], frame_box[3], read_frame(path)), flush=True)
            time.sleep(max(0.0, args.every - (time.time() - started)))
    except KeyboardInterrupt:
        pass
    print("%d frames in %s" % (number, out))
    return 0


def cmd_read(args):
    """Read every saved frame with the host reader and count the frames with a card."""
    ensure_host()
    names = sorted(name for name in os.listdir(args.dir) if name.endswith(".ppm"))
    cards = 0
    for name in names:
        result = read_frame(os.path.join(args.dir, name))
        cards += result.startswith("card")
        print("%s  %s" % (name, result))
    print("%d of %d frames with a card" % (cards, len(names)))
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list").set_defaults(run=cmd_list)
    grab = commands.add_parser("grab")
    grab.add_argument("--every", type=float, default=1.0, help="seconds between frames")
    grab.add_argument("--count", type=int, default=0, help="frames, 0 = until Ctrl-C")
    grab.add_argument("--crop", help="X,Y,W,H of the CarPlay screen in the window's pixels (default: all but the "
                                     "title bar)")
    grab.add_argument("--out", help="folder (default local/waze-frames/<date-time>)")
    grab.set_defaults(run=cmd_grab)
    read = commands.add_parser("read")
    read.add_argument("dir")
    read.set_defaults(run=cmd_read)
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
