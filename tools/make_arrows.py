#!/usr/bin/env python3
"""The maneuver arrows: drawn as SVG in apps/playnav/arrows/, turned into the tables the code uses.

  python3 tools/make_arrows.py                   writes sdk/nbte/nav_arrows.py (the dictionary: name -> shapes),
                                                 src/pn_arrows.h and src/pn_arrow_ids.h (the same as C tables)
  python3 tools/make_arrows.py --sheet OUT.png   also draws every arrow on one sheet, cluster and HUD size

Why: the instrument cluster and the HUD take no pictures from us, only polygons ("fill these points"), so an arrow
is a short list of points. Editing points by hand gave crooked arrows; an SVG opens in any browser or editor.

What an SVG may hold (viewBox 0 0 220 158: the cluster's picture, 1 unit = 1 pixel there, 0.45 on the HUD):
  - a <path> with a stroke: a stem with rounded bends; marker-end="url(#id)" puts the arrow head of that <marker>
    on its end, joined to the stem;
  - a <path> with a fill: its outline, a second loop is a hole;
  - white is the way to go, any darker colour is the road not taken (grey; left out where the display has no grey).
Path commands M L H V C Q Z, absolute or relative; no transforms, no arcs (editors export those as C).

lane_*.svg (viewBox 0 0 64 36, one pixel of the cluster's lane row, 0.45 on the HUD) are the lane arrows, one direction
each, all on the same stem (x 32), so a lane with several directions is those drawings on top of each other.
NAME_beside is the form next to another direction of the same lane: it leaves the stem lower. Drawn for the right
side (the U-turn too); the left one is the mirror image, made on the head unit.
digit_0.svg ... digit_9.svg (viewBox 0 0 64 100) are the exit numbers that stand in the roundabout.
NAME_right.svg also gives NAME_left, mirrored, unless there is a NAME_left.svg; uturn.svg gives uturn_right.
Host only, standard library.
"""
import argparse
import math
import os
import re
import sys
import xml.etree.ElementTree as ElementTree

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ARROWS_DIR = os.path.join(APP, "arrows")
sys.path.insert(0, os.path.join(APP, "vendor"))       # the nbte package (vendor/nbte -> sdk/nbte)

# The order is the arrow's number in the C code and in the tile pictures: append only.
NAMES = ("straight", "slight_right", "right", "slight_left", "left", "uturn", "sharp_right", "sharp_left",
         "keep_right", "keep_left", "exit_right", "exit_left", "end_right", "end_left", "merge", "uturn_right",
         "arrive", "arrive_right", "arrive_left")
LANE_NAMES = ("straight", "slight_right", "right", "sharp_right", "uturn_right", "slight_right_beside",
              "right_beside", "sharp_right_beside", "uturn_right_beside")
WIDTH = 220
MOST_POINTS = 34           # a polygon has to fit one hudsend argument (PN_ARG_BYTES)
SVG = "{http://www.w3.org/2000/svg}"
WORDS = re.compile(r"[MLHVCQZmlhvcqz]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?")
PARAMETERS = {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6, "Q": 4, "Z": 0}


def curve(points, tolerance):
    """Points of a Bezier curve after its first one, as few as keep it within the tolerance."""
    order = len(points) - 1
    bend = max(math.dist((a[0] + c[0], a[1] + c[1]), (2 * b[0], 2 * b[1]))
               for a, b, c in zip(points, points[1:], points[2:]))
    steps = max(1, math.ceil(math.sqrt(order * (order - 1) * bend / (8 * tolerance))))
    out = []
    for step in range(1, steps + 1):
        t, level = step / steps, points
        while len(level) > 1:
            level = [(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t) for a, b in zip(level, level[1:])]
        out.append(level[0])
    return out


def path_loops(text, tolerance):
    """[(points, closed)] of an SVG path's subpaths."""
    words, at, loops, here, command = WORDS.findall(text), 0, [], (0.0, 0.0), ""
    while at < len(words):
        if words[at].isalpha():
            command, at = words[at], at + 1
        kind, count = command.upper(), PARAMETERS[command.upper()]
        values, at = [float(word) for word in words[at:at + count]], at + count
        base = here if command.islower() else (0.0, 0.0)
        if kind == "Z":
            loops[-1][1], here = True, loops[-1][0][0]
            continue
        if kind == "H":
            points = [(values[0] + base[0], here[1])]
        elif kind == "V":
            points = [(here[0], values[0] + base[1])]
        else:
            points = [(x + base[0], y + base[1]) for x, y in zip(values[::2], values[1::2])]
        if kind == "M":
            loops.append([points[:1], False])
            command = "l" if command == "m" else "L"          # more pairs after M are lines
        elif kind in "CQ":
            loops[-1][0].extend(curve([here] + points, tolerance))
        else:
            loops[-1][0].extend(points)
        here = points[-1]
    return loops


def directions(line):
    """The unit direction at every point of a line; between two pieces their mean, lengthened to keep the width."""
    parts = [((b[0] - a[0]) / math.dist(a, b), (b[1] - a[1]) / math.dist(a, b)) for a, b in zip(line, line[1:])]
    out = [parts[0]]
    for one, two in zip(parts, parts[1:]):
        x, y = one[0] + two[0], one[1] + two[1]
        square = x * x + y * y
        out.append((2 * x / square, 2 * y / square))
    return out + [parts[-1]]


def stem_outline(line, width, head):
    """The outline of a stroked line; head: marker points (along, across) joined to its end."""
    line = [p for i, p in enumerate(line) if i == 0 or math.dist(p, line[i - 1]) > 1e-6]
    ways, half = directions(line), width / 2
    left = [(x + dy * half, y - dx * half) for (x, y), (dx, dy) in zip(line, ways)]
    right = [(x - dy * half, y + dx * half) for (x, y), (dx, dy) in zip(line, ways)]
    (x, y), (dx, dy) = line[-1], ways[-1]
    return left + [(x + dx * along - dy * across, y + dy * along + dx * across) for along, across in head] + right[::-1]


def with_hole(outer, inner):
    """One outline of a loop with a hole: walked round the hole by a cut at the nearest points."""
    area = [sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(loop, loop[1:] + loop[:1])) for loop in (outer, inner)]
    if area[0] * area[1] > 0:
        inner = inner[::-1]
    _, i, j = min((math.dist(p, q), i, j) for i, p in enumerate(outer) for j, q in enumerate(inner))
    return outer[:i + 1] + inner[j:] + inner[:j + 1] + outer[i:]


def tidy(points):
    """Whole pixels, without repeated points and points on a straight line."""
    points = [(math.floor(x + 0.5), math.floor(y + 0.5)) for x, y in points]
    points = [p for i, p in enumerate(points) if p != points[i - 1]]
    return tuple(b for a, b, c in zip(points[-1:] + points[:-1], points, points[1:] + points[:1])
                 if (b[0] - a[0]) * (c[1] - b[1]) != (b[1] - a[1]) * (c[0] - b[0])
                 or (b[0] - a[0]) * (c[0] - b[0]) + (b[1] - a[1]) * (c[1] - b[1]) < 0)


def is_context(colour):
    """True for the road not taken: any colour darker than near white."""
    digits = colour.lstrip("#")
    digits = "".join(c * 2 for c in digits) if len(digits) == 3 else digits
    return {"white": 255}.get(colour) is None and int(digits[:2], 16) < 200


def shape(path, markers, tolerance):
    """(context, points) of one <path>."""
    loops = path_loops(path.get("d"), tolerance)
    stroke, marker = path.get("stroke"), path.get("marker-end")
    if not stroke:
        loops = [points[:-1] if points[0] == points[-1] else points for points, _ in loops]
        outline = loops[0] if len(loops) == 1 else with_hole(*loops)
        return is_context(path.get("fill", "#000")), tidy(outline)
    head = path_loops(markers[marker[5:-1]], tolerance)[0][0] if marker else []
    return is_context(stroke), tidy(stem_outline(loops[0][0], float(path.get("stroke-width", 1)), head))


def read_svg(file_name):
    """The shapes of one drawing, the first one at the back."""
    root = ElementTree.parse(file_name).getroot()
    markers = {m.get("id"): m.find(SVG + "path").get("d") for m in root.iter(SVG + "marker")}
    inside = {id(path) for m in root.iter(SVG + "marker") for path in m}
    shapes = []
    for path in root.iter(SVG + "path"):
        if id(path) in inside:
            continue
        tolerance = 0.3
        while len(shape(path, markers, tolerance)[1]) > MOST_POINTS:
            tolerance *= 1.2
        shapes.append(shape(path, markers, tolerance))
    return tuple(shapes)


def mirrored(shapes):
    """The same drawing for the other side."""
    return tuple((context, tuple((WIDTH - x, y) for x, y in points)) for context, points in shapes)


def read_all():
    """name -> shapes for every arrow of NAMES."""
    def drawing(name):
        return os.path.join(ARROWS_DIR, name + ".svg")
    out = {}
    for name in NAMES:
        other = "uturn" if name == "uturn_right" else name.replace("_left", "_right") if "_left" in name else "right"
        out[name] = read_svg(drawing(name)) if os.path.exists(drawing(name)) else mirrored(read_svg(drawing(other)))
    return out


def read_digits():
    """The digits of the exit number, "0" to "9" -> shapes."""
    return {digit: read_svg(os.path.join(ARROWS_DIR, "digit_%s.svg" % digit)) for digit in "0123456789"}


def read_lanes():
    """The lane arrows, name -> shapes."""
    return {name: read_svg(os.path.join(ARROWS_DIR, "lane_%s.svg" % name)) for name in LANE_NAMES}


def table(name, drawings):
    """Lines of one dictionary: name -> shapes."""
    lines = [name + " = {"]
    for key, shapes in drawings.items():
        lines.append('    "%s": (' % key)
        for context, points in shapes:
            words = ["(%d, %d)," % point for point in points]
            lines.append("        (%s, (" % context)
            lines += ["            " + " ".join(words[i:i + 8]) for i in range(0, len(words), 8)]
            lines.append("        )),")
        lines.append("    ),")
    return lines + ["}"]


def python_table(arrows, digits, lanes):
    """The text of nbte/nav_arrows.py."""
    lines = ['"""The maneuver arrows as polygons: name -> ((road not taken, points), ...), back to front, in pixels of',
             "the 6WB picture (221 x 158). Generated from the drawings in apps/playnav/arrows/ by",
             'apps/playnav/tools/make_arrows.py: edit the SVG, not this file."""', ""]
    lines += table("ARROWS", arrows)
    lines += ["", "# The exit number in a roundabout, in a box of 64 x 100."]
    lines += table("DIGITS", digits)
    lines += ["", "# One direction of a lane each, stem at x 32 of a box of 64 x 36 (left ones: mirrored)."]
    lines += table("LANES", lanes)
    return "\n".join(lines + [""])


def draw_sheet(arrows, lanes, out):
    """Every arrow at the cluster's size (twice as large) with the HUD's size beside it, white and grey on black."""
    from PIL import Image, ImageDraw
    columns, cell, smooth = 5, (330, 200), 4
    drawings = list(arrows.values()) + list(lanes.values())
    rows = math.ceil(len(drawings) / columns)
    sheet = Image.new("RGB", (columns * cell[0] * smooth, rows * cell[1] * smooth))
    draw = ImageDraw.Draw(sheet)
    for index, shapes in enumerate(drawings):
        left, top = index % columns * cell[0], index // columns * cell[1]
        for scale, dx, dy in ((1.0, 5, 20), (0.45, 222, 75)):
            for context, points in shapes:
                draw.polygon([((left + dx + x * scale) * smooth, (top + dy + y * scale) * smooth) for x, y in points],
                             fill=(110, 110, 110) if context else (255, 255, 255))
    sheet.resize((columns * cell[0], rows * cell[1]), Image.LANCZOS).save(out)


def main():
    """Read the drawings, write the tables."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sheet", metavar="OUT.png", help="also draw every arrow on one picture (needs Pillow)")
    options = parser.parse_args()
    arrows = read_all()
    digits, lanes = read_digits(), read_lanes()
    with open(os.path.join(APP, "vendor", "nbte", "nav_arrows.py"), "w", encoding="ascii") as handle:
        handle.write(python_table(arrows, digits, lanes))
    from nbte import nav                                       # after the table it is made from
    for name, text in (("pn_arrows.h", nav.c_header()), ("pn_arrow_ids.h", nav.c_ids())):
        with open(os.path.join(APP, "src", name), "w", encoding="ascii") as handle:
            handle.write(text)
    if options.sheet:
        draw_sheet(arrows, lanes, options.sheet)
    print("%d arrows, %d lane arrows, at most %d points in a shape" % (
        len(arrows), len(lanes), max(len(points) for shapes in arrows.values() for _, points in shapes)))


if __name__ == "__main__":
    main()
