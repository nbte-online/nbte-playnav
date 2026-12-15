#!/usr/bin/env python3
"""Build the resource archives named by PlayNav.manifest, for the "Route" main-menu tile (pad 350 in PlayNav.xml).

  PlayNav_ALL_Texts.zip   <lang>.txt with "id=text" lines (PluginsCoded text DB format)
  PlayNav_ALL_Images.zip  <imageId>.png: the tile pictures, one per tile.txt picture name, and the pad row preview

Why: the tile shows the next maneuver as a large picture, and an HMI pad takes pictures only by ImageDB id
(sdk/nbte/c/nbte_pad.hpp). The arrows are the polygons the cluster gets (nbte.nav ARROWS), filled white, so the tile
and the cluster show the same drawing. Every id used in PlayNav.xml and src/playnav_app.cpp must exist here.

Usage: python3 res/make_db.py [outdir]   (default: res/)
"""
import math
import os
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "vendor"))   # the nbte package (vendor/nbte -> sdk/nbte)
from nbte import nav, png  # noqa: E402

LANGS = {"de": "Deutsch", "en-UK": "English (UK)", "en-US": "English (US)", "es-ES": "Espanol",
         "es-US": "Espanol (US)", "fr-FR": "Francais", "fr-CA": "Francais (CA)", "it": "Italiano",
         "pt": "Portugues", "ru": "Russian"}

TEXT_PAD_ENTRY = 1          # textIdModel 345: pad row label in "Contents of main menu"
TEXT_BLANK = 2              # defaultValue of the pad's String columns (CustomMapping needs an existing text id)
LABELS = {
    TEXT_PAD_ENTRY: {"en": "CarPlay route", "de": "CarPlay-Route", "ru": "Маршрут CarPlay", "fr": "Itinéraire CarPlay",
                     "it": "Percorso CarPlay", "es": "Ruta CarPlay", "pt": "Rota CarPlay"},
    TEXT_BLANK: {"en": " "},
}

IMAGE_PAD_PREVIEW = 58001   # imageIdModel 346
IMAGE_TILE0 = 58010         # + index in PICTURES (src/playnav_app.cpp kTileImage0)
PICTURES = list(nav.ARROWS) + ["roundabout", "camera", "none"]   # tile.txt picture names, in id order
SIZE = 150                  # the Not_Pad picture is drawn at its own size (Apps uses 150 px)
WHITE, GREY = (255, 255, 255), (150, 150, 150)
ARROW_CENTRE = (110, 85)    # middle of the nbte.nav arrow box (x 33..187, y 20..150)
ARROW_SCALE = 0.8


def inside(polygon, x, y):
    """Even-odd test of a point against a polygon of (x, y) points."""
    hit = False
    for (ax, ay), (bx, by) in zip(polygon, polygon[1:] + polygon[:1]):
        if (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay):
            hit = not hit
    return hit


def arrow_shape(points):
    """The nbte.nav polygon placed on the tile canvas."""
    cx, cy = ARROW_CENTRE
    polygon = [((px - cx) * ARROW_SCALE + SIZE / 2, (py - cy) * ARROW_SCALE + SIZE / 2) for px, py in points]
    return lambda x, y: inside(polygon, x, y)


def roundabout(x, y):
    """A ring with the way out to the top: the exit number is in the cluster, the tile shows only the kind."""
    r = math.hypot(x - 75, y - 88)
    ring = 26 <= r <= 38
    stem = 64 <= x <= 86 and (y >= 120 or 20 <= y <= 56)
    head = y < 34 and abs(x - 75) <= (34 - y) * 1.1 and y >= 12
    return ring or stem or head


def camera(x, y):
    """A camera seen from the side: body, lens ring, viewfinder."""
    body = 30 <= x <= 120 and 50 <= y <= 110
    lens = math.hypot(x - 75, y - 80) <= 20
    finder = 50 <= x <= 80 and 38 <= y <= 52
    return (body or finder) and not lens or 9 >= math.hypot(x - 75, y - 80)


SHAPES = {name: arrow_shape(points) for name, points in nav.ARROWS.items()}
SHAPES.update({"roundabout": roundabout, "camera": camera, "none": arrow_shape(nav.ARROWS["straight"])})


def picture_png(name, size=SIZE):
    """PNG bytes of one tile picture: white (grey for "none") on transparent, 4 x 4 samples a pixel."""
    shape = SHAPES[name]
    r, g, b = GREY if name == "none" else WHITE
    scale = SIZE / size
    samples = [(i + 0.5) / 4 for i in range(4)]
    pixels = bytearray()
    for y in range(size):
        for x in range(size):
            hits = sum(shape((x + dx) * scale, (y + dy) * scale) for dx in samples for dy in samples)
            pixels += bytes((r, g, b, round(255 * hits / 16)))
    return png.encode(size, size, bytes(pixels), "rgba")


def texts_for(lang):
    """id -> text of one TextDB language file ("de", "en-UK", "ru", ...)."""
    base = lang.split("-")[0]
    return {text_id: by_lang.get(base, by_lang["en"]) for text_id, by_lang in LABELS.items()}


def main():
    """Write both archives into the output folder."""
    out = sys.argv[1] if len(sys.argv) > 1 else HERE
    texts_zip = os.path.join(out, "PlayNav_ALL_Texts.zip")
    with zipfile.ZipFile(texts_zip, "w", zipfile.ZIP_DEFLATED) as z:
        for lang, name in LANGS.items():
            body = "100000=%s\n" % name + "".join("%d=%s\n" % kv for kv in sorted(texts_for(lang).items()))
            z.writestr(lang + ".txt", body.encode("utf-8"))
    images_zip = os.path.join(out, "PlayNav_ALL_Images.zip")
    with zipfile.ZipFile(images_zip, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("%d.png" % IMAGE_PAD_PREVIEW, picture_png("right", 160))
        for index, name in enumerate(PICTURES):
            z.writestr("%d.png" % (IMAGE_TILE0 + index), picture_png(name))
    print("wrote %s, %s" % (texts_zip, images_zip))


if __name__ == "__main__":
    main()
