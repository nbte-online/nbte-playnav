"""PlayNav tests on the host (no car, no phone, no QNX toolchain):

  * the C iAP2 decoder (src/pn_iap2.c) gives the same hints as sdk/nbte/iap2.py, for any split of the stream
  * the C message builder (src/pn_nav.c) gives the same HUDTerminal messages as sdk/nbte/nav.py
  * src/pn_arrows.h is what nbte.nav generates now
  * the screen text fits the screen
  * the daemon end to end: stream file -> the hudsend arguments (a sink file instead of the displays) -> screen.txt
  * beyond the twin: route state, why there is no hint, lanes (0x5204) and the lane strip; the daemon keeps a
    hint through a gap (grace_s) or a not yet described maneuver (wait_s), hides at arrival, at the end of the iAP2
    process and while the BMW navigation guides (the yield file)
  * the iAP2 hook (src/pn_hook.c) between a driver (tests/hook_host.c) and a phone (this test, on a socket pair):
    what goes to the phone, what the driver gets, what lands in the stream file

Run: python3 tools/test.py PlayNav
"""
import base64
import gzip
import json
import math
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte import hudterm, iap2, kilist, nav, nav_arrows                                         # noqa: E402

CFLAGS = ["-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Wall", "-Wextra", "-Werror",
          "-I", os.path.join(APP, "vendor", "nbte", "c"), "-I", os.path.join(APP, "src")]
CORE = ["src/pn_iap2.c", "src/pn_nav.c", "src/pn_layout.c", "src/pn_list.c"]
ARROW_TEXT = {"uturn": "U-turn", "uturn_right": "U-turn right", "end_right": "right at the end",
              "end_left": "left at the end", "arrive": "arrival", "arrive_right": "arrival, right",
              "arrive_left": "arrival, left"}                     # the others: the name with spaces
ARROW_INDEX = {name: index for index, name in enumerate(nav.ARROWS)}
SCREEN_COLUMNS = 33
BIN = {}


def arrow_text(name):
    """What the daemon calls an arrow of nbte.nav."""
    return ARROW_TEXT.get(name, name.replace("_", " "))



def setUpModule():
    BIN["dir"] = tempfile.mkdtemp(prefix="playnav-test-")
    for name, sources in {"core": ["tests/core_host.c"] + CORE, "daemon": ["src/playnav.c", "src/pn_waze.c", "src/pn_screen.c"] + CORE}.items():
        BIN[name] = os.path.join(BIN["dir"], name)
        subprocess.run(["cc", *CFLAGS, *[os.path.join(APP, source) for source in sources], "-o", BIN[name]],
                       check=True)
    BIN["waze"] = os.path.join(BIN["dir"], "waze")
    subprocess.run(["cc", *CFLAGS, os.path.join(APP, "tests", "waze_host.c"), os.path.join(APP, "src", "pn_waze.c"),
                    "-o", BIN["waze"]], check=True)
    BIN["hook"] = os.path.join(BIN["dir"], "hook")
    subprocess.run(["cc", *CFLAGS, "-DPN_HOOK_TEST", os.path.join(APP, "tests", "hook_host.c"),
                    os.path.join(APP, "src", "pn_hook.c"), "-o", BIN["hook"]], check=True)


def tearDownModule():
    shutil.rmtree(BIN["dir"], ignore_errors=True)


def core(*arguments, stdin=None):
    return subprocess.run([BIN["core"], *[str(argument) for argument in arguments]], input=stdin, check=True,
                          stdout=subprocess.PIPE).stdout.decode()


def arguments_of(messages):
    """The INST:FKT:HEX words of the hudsend command line nbte builds for the messages."""
    return " ".join(hudterm.hudsend_command(messages, "hudsend").split()[1:])


def hint_line(hint):
    if hint is None:
        return "-"
    return "%s %s %s|" % (arrow_text(hint[0]), hint[1], hint[2])


def python_hints(stream, chunk):
    """The hint after every `chunk` bytes, the way core_host decode prints it."""
    session, lines, hint = iap2.Session(), [], None
    for at in range(0, len(stream), chunk):
        for hint in session.feed(stream[at:at + chunk]):
            pass
        lines.append(hint_line(session.guidance.hint()))
    return lines


class TileTest(unittest.TestCase):
    """pn_tile: the main-menu tile's picture name and UTF-8 line (PlayNav 0.7.0; UTF-8 since 0.8.6)."""

    def tile(self, *arguments):
        return subprocess.run([BIN["core"], "tile", *arguments], check=True, stdout=subprocess.PIPE).stdout

    def test_no_route(self):
        self.assertEqual(self.tile(), b"none\nNo route\ninfo=\n")

    def test_arrow_distance_road(self):
        self.assertEqual(self.tile("2", "150", "m", "Main St"), b"right\n150 m  Main St\ninfo=150 m  Main St\n")

    def test_home_line_keeps_utf8(self):
        info = self.tile("4", "1.2", "km", "\u0412\u0443\u043b\u0438\u0446\u044f").decode().splitlines()[2]
        self.assertEqual(info, "info=1.2 km  \u0412\u0443\u043b\u0438\u0446\u044f")

    def test_roundabout_and_camera(self):
        self.assertTrue(self.tile("0@2", "300", "m", "").startswith(b"roundabout\n300 m\n"))
        self.assertTrue(self.tile("camera", "1.2", "km", "").startswith(b"camera\n"))

    def test_utf8_and_room(self):
        line = self.tile("4", "1.2", "km", "Stra\u00dfe des 17. Juni \u0416").splitlines()[1].decode()
        self.assertEqual(line, "1.2 km  Stra\u00dfe des 1")
        line = self.tile("4", "1", "km", "вул. Шевченка").splitlines()[1]
        self.assertEqual(line.decode(), "1 km  вул. Шевченка")
        self.assertEqual(len(self.tile("4", "1.2", "km", "\u0416" * 30).splitlines()[1].decode()), 20)
        line = self.tile("4", "1", "km", "a\u0007\U0001F697b").splitlines()[1]
        self.assertEqual(line.decode(), "1 km  a\U0001F697b")


class Decoder(unittest.TestCase):
    def test_same_hints_as_python_for_any_split(self):
        stream = iap2.demo_stream()
        for chunk in (1, 7, 64, 4096):
            self.assertEqual(core("decode", chunk, stdin=stream).splitlines(), python_hints(stream, chunk), chunk)

    def test_damage_between_packets_is_skipped(self):
        stream = iap2.demo_stream()
        noisy = b"\xff\x5a\x00" + stream[:40] + b"\xff\xff\x5a\x01\x02" + stream
        self.assertEqual(core("decode", len(noisy), stdin=noisy).splitlines(), python_hints(noisy, len(noisy)))
        self.assertNotEqual(core("decode", len(noisy), stdin=noisy).strip(), "-")

    def test_link_synchronisation_forgets_the_route(self):
        stream = iap2.demo_stream() + iap2.link_packet(b"", 0, control=0x80)
        self.assertEqual(core("decode", len(stream), stdin=stream).strip(), "-")

    def test_arrows_by_type_and_exit_angle(self):
        angles = (-180, -165, -164, -115, -114, -65, -64, -20, -19, 0, 19, 20, 64, 65, 114, 115, 164, 165, 180)
        cases = [(type_, None, left) for type_ in range(100) if not 28 <= type_ <= 46 for left in (False, True)]
        cases += [(type_, angle, False) for type_ in (0, 8, 9) for angle in angles]
        for sequence, (type_, angle, left) in enumerate(cases):
            sequence %= 200
            maneuver = [(1, bytes([0, 5])), (3, bytes([type_])), (8, bytes([left]))]
            if angle is not None:
                maneuver.append((11, (angle & 0xFFFF).to_bytes(2, "big")))
            route = [(11, b"90\0"), (12, bytes([2])), (13, bytes([0, 5]))]
            stream = (iap2.link_packet(iap2.control_message(0x5202, maneuver), sequence)
                      + iap2.link_packet(iap2.control_message(0x5201, route), sequence + 1))
            expected = arrow_text(iap2.arrow_of(type_, angle, left))
            self.assertEqual(core("decode", len(stream), stdin=stream).strip(), "%s 90 m|" % expected,
                             (type_, angle, left))

    def test_start_marker_close_by_gives_way_to_the_next_maneuver(self):
        # after a reroute the list starts with "start route" (type 11) a few metres ahead: within 30 m the next
        # maneuver is shown with its own distance from the marker (ManeuverUpdate 6/7); farther, or without that
        # distance, the marker itself
        def stream(distance, unit, between=True, second=True):
            start = [(1, bytes([0, 7])), (3, bytes([11])), (4, b"Start\0")]
            turn = [(1, bytes([0, 8])), (3, bytes([2])), (4, b"Main St\0")]
            if between:
                turn += [(6, b"0,4\0"), (7, bytes([0]))]
            route = [(11, distance.encode() + b"\0"), (12, bytes([unit])),
                     (13, bytes([0, 7, 0, 8]) if second else bytes([0, 7]))]
            return (iap2.link_packet(iap2.control_message(0x5202, start), 1)
                    + iap2.link_packet(iap2.control_message(0x5202, turn), 2)
                    + iap2.link_packet(iap2.control_message(0x5201, route), 3))
        cases = [(("20", 2), "right 0,4 km|Main St"), (("30", 2), "right 0,4 km|Main St"),
                 (("0.02", 0), "right 0,4 km|Main St"), (("90", 4), "right 0,4 km|Main St"),
                 (("40", 2), "straight 40 m|Start"), (("0,1", 0), "straight 0,1 km|Start"),
                 (("20", 2, False), "straight 20 m|Start"), (("20", 2, True, False), "straight 20 m|Start")]
        for args, expected in cases:
            data = stream(*args)
            self.assertEqual(core("decode", len(data), stdin=data).strip(), expected, args)

    def test_street_falls_back_to_the_description_then_the_current_road(self):
        def decode(road=None, description=None, current=None):
            turn = [(1, bytes([0, 3])), (3, bytes([2]))]
            if road is not None:
                turn.append((4, road.encode() + b"\0"))
            if description is not None:
                turn.append((2, description.encode() + b"\0"))
            route = [(11, b"150\0"), (12, bytes([2])), (13, bytes([0, 3]))]
            if current is not None:
                route.append((3, current.encode() + b"\0"))
            data = (iap2.link_packet(iap2.control_message(0x5202, turn), 1)
                    + iap2.link_packet(iap2.control_message(0x5201, route), 2))
            return core("decode", len(data), stdin=data).strip()
        self.assertEqual(decode("Main St", "Turn right", "High St"), "right 150 m|Main St")
        self.assertEqual(decode("", "Turn right", "High St"), "right 150 m|Turn right")
        self.assertEqual(decode(None, None, "High St"), "right 150 m|High St")
        self.assertEqual(decode(), "right 150 m|")

    def test_roundabout_exit_number_and_angle(self):
        # (type, angle) -> what decode prints: RoundaboutExit1..19 are types 28..46; without an angle the arrow's
        cases = [((28, 90), "right@1:90"), ((29, 0), "straight@2:0"), ((30, -90), "left@3:-90"),
                 ((31, None), "straight@4:0"), ((46, -170), "U-turn@19:-170"), ((6, 45), "slight right"),
                 ((27, 0), "arrival")]
        for sequence, ((type_, angle), expected) in enumerate(cases):
            maneuver = [(1, bytes([0, 5])), (3, bytes([type_]))]
            if angle is not None:
                maneuver.append((11, s16(angle)))
            route = [(11, b"90\0"), (12, bytes([2])), (13, bytes([0, 5]))]
            stream = (iap2.link_packet(iap2.control_message(0x5202, maneuver), sequence)
                      + iap2.link_packet(iap2.control_message(0x5201, route), sequence + 1))
            self.assertEqual(core("decode", len(stream), stdin=stream).strip(), "%s 90 m|" % expected, (type_, angle))


def route_update(index=None, state=1, distance="300", unit=2, lane_index=None, lanes_showing=None, source=None):
    """RouteGuidanceUpdate; index None = an empty maneuver list; source = (name, supports route guidance)."""
    parameters = [(iap2.ROUTE_STATE, bytes([state])),
                  (iap2.MANEUVER_LIST, b"" if index is None else index.to_bytes(2, "big")),
                  (iap2.DISTANCE_TO_MANEUVER_TEXT, distance.encode() + b"\0"),
                  (iap2.DISTANCE_TO_MANEUVER_UNIT, bytes([unit]))]
    if lane_index is not None:
        parameters.append((16, lane_index.to_bytes(2, "big")))
    if lanes_showing is not None:
        parameters.append((18, bytes([lanes_showing])))
    if source is not None:
        parameters += [(19, source[0].encode() + b"\0"), (20, bytes([source[1]]))]
    return iap2.control_message(iap2.ROUTE_GUIDANCE_UPDATE, parameters)


def maneuver_update(index, type_, road=None):
    extra = [] if road is None else [(4, road.encode() + b"\0")]
    return iap2.control_message(iap2.MANEUVER_UPDATE, [(iap2.MANEUVER_INDEX, index.to_bytes(2, "big")),
                                                       (iap2.MANEUVER_TYPE, bytes([type_]))] + extra)


def s16(value):
    return (value & 0xFFFF).to_bytes(2, "big")


def lane_information(position, status, angles=(), highlight=None):
    body = iap2.parameter(0, position.to_bytes(2, "big")) + iap2.parameter(1, bytes([status]))
    if angles:
        body += iap2.parameter(2, b"".join(s16(a) for a in angles))
    body += iap2.parameter(3, s16(1000 if highlight is None else highlight))
    return 2, body


def lane_guidance(index, *lanes):
    return iap2.control_message(iap2.LANE_GUIDANCE, [(1, index.to_bytes(2, "big")), *lanes])


class Route(unittest.TestCase):
    def route(self, *messages):
        return core("route", 1 << 20, stdin=packets(*messages)).strip()

    def test_why_there_is_no_hint(self):
        self.assertEqual(self.route(route_update(None, 1)), "gap 1 -")
        self.assertEqual(self.route(route_update(3, 5)), "waiting 5 -")
        self.assertEqual(self.route(maneuver_update(3, 2), route_update(3, 1)), "hint 1 -")
        self.assertEqual(self.route(maneuver_update(3, 2), route_update(3, 2)), "arrived 2 -")
        self.assertEqual(self.route(iap2.now_playing_message("x")), "nothing -1 -")
        stream = packets(maneuver_update(3, 2), route_update(3, 1)) + iap2.link_packet(b"", 0, control=iap2.SYN)
        self.assertEqual(core("route", len(stream), stdin=stream).strip(), "nothing -1 -")

    def test_source_without_route_guidance(self):
        self.assertEqual(self.route(route_update(None, 1, source=("Waze", 0))), "gap 1 source=Waze/1 -")
        self.assertEqual(self.route(maneuver_update(3, 2), route_update(3, 1, source=("Maps", 1))),
                         "hint 1 source=Maps/0 -")
        stream = packets(route_update(None, 1, source=("Waze", 0))) + iap2.link_packet(b"", 0, control=iap2.SYN)
        self.assertEqual(core("route", len(stream), stdin=stream).strip(), "nothing -1 -")

    def test_lanes_sorted_by_position_and_the_row_shown_now(self):
        lanes = lane_guidance(7, lane_information(2, 0, (90,)), lane_information(0, 2, (0, 45), 0),
                              lane_information(1, 1, (-30,)))
        other = lane_guidance(8, lane_information(0, 1))
        self.assertEqual(self.route(lanes, other, route_update(None, lane_index=7)),
                         "gap 1 2/0/0,45;1/x/-30;0/x/90")
        self.assertEqual(self.route(lanes, other, route_update(None, lane_index=8)), "gap 1 1/x/")
        self.assertEqual(self.route(lanes, route_update(None, lane_index=7, lanes_showing=0)), "gap 1 -")
        self.assertEqual(self.route(lanes, route_update(None, lane_index=9)), "gap 1 -")

    def test_a_row_hidden_before_the_turn_stays_until_the_maneuver_changes(self):
        lanes = lane_guidance(7, lane_information(0, 2, (0,), 0), lane_information(1, 1, (90,)))
        shown = [maneuver_update(3, 2), lanes, route_update(3, lane_index=7)]
        self.assertEqual(self.route(*shown), "hint 1 2/0/0;1/x/90")
        self.assertEqual(self.route(*shown, route_update(3, lane_index=7, lanes_showing=0)), "hint 1 2/0/0;1/x/90")
        self.assertEqual(self.route(*shown, maneuver_update(4, 1), route_update(4, lanes_showing=0)), "hint 1 -")
        self.assertEqual(self.route(*shown, route_update(None, lanes_showing=0)), "gap 1 -")
        self.assertEqual(self.route(maneuver_update(3, 2), lanes, route_update(3, lane_index=7, lanes_showing=0)),
                         "hint 1 -")

    def test_a_lane_set_sent_again_replaces_the_old(self):
        first = lane_guidance(1, lane_information(0, 1), lane_information(1, 1))
        again = lane_guidance(1, lane_information(0, 2, (10,)))
        self.assertEqual(self.route(first, again, route_update(None, lane_index=1)), "gap 1 2/x/10")

    def test_many_lane_sets_keep_the_one_shown(self):
        sets = [lane_guidance(i, lane_information(0, 1 + i % 2)) for i in range(20)]
        self.assertEqual(self.route(sets[0], route_update(None, lane_index=0), *sets[1:]), "gap 1 1/x/")


def lane_direction(angle):
    """Quarter turns of a lane angle: 0 straight, 1 slight, 2 turn, 3 sharp, 4 U-turn, minus to the left."""
    kind = sum(abs(angle) >= limit for limit in (20, 65, 115, 165))
    return -kind if angle < 0 or angle == 180 else kind


def lane_drawing(direction, directions):
    """Points of one direction from the foot of the stem, chosen by what else the lane allows."""
    name = ("straight", "slight_right", "right", "sharp_right", "uturn_right")[abs(direction)]
    upward = bool({-1, 0, 1} & directions)
    if direction and (upward if abs(direction) == 2 else len(directions) > 1):
        name += "_beside"
    return [((x - 32) * (-1 if direction < 0 else 1), y - 35) for x, y in nav_arrows.LANES[name][0][1]]


LANE_CELLS = {0: (283, 3, 39, 1000, 830, 50, 10, 2), 2: (184, 73, 89, 480, 380, 26, 5, 1)}


def cut(value, by):
    """C's division: towards zero."""
    return int(math.copysign(abs(value) // by, value))


def pixels(thousandths):
    return cut(thousandths + math.copysign(500, thousandths), 1000)


def road_point(cell, lateral, y):
    """A point of the road: thousandths of a pixel from its middle at the near end; the far end is 0.8 as wide."""
    width, top, bottom = cell[:3]
    scale = 1000 - 200 * (bottom - y) // (bottom - top)
    whole = cut(lateral, 1000)
    return width // 2 + pixels(whole * scale + cut((lateral - whole * 1000) * scale, 1000)), y


def lane_pieces(cell, count, pitch, take):
    """(colour, outline) of the road under the arrows: surface, lanes to take, edges and dashes."""
    top, bottom, line = cell[1], cell[2], cell[7]
    border = [(2 * k - count) * pitch * 500 for k in range(count + 1)]

    def piece(left, right, far, near):
        return [road_point(cell, left, near), road_point(cell, left, far),
                road_point(cell, right, far), road_point(cell, right, near)]
    pieces = [(3, piece(border[0], border[-1], top, bottom))]
    pieces += [(5, piece(border[k], border[k + 1], top, bottom)) for k in range(count) if take[k]]
    dash = (bottom - top) * 2 // 5
    for k in range(count + 1):
        at = border[k] - (line * 1000 if k == count else 0)
        for far, near in [(top, bottom)] if k in (0, count) else [(top, top + dash), (bottom - dash, bottom)]:
            left = piece(at, at, far, near)[:2]
            pieces.append((4, left + [(left[1][0] + line, far), (left[0][0] + line, near)]))
    return pieces


def lane_arrows(cell, made, pitch, take):
    """(colour, outline) of the arrows: other directions, those of the lanes to take, then the way to go."""
    top, bottom, across, along, margin = cell[1], cell[2], cell[3], cell[4], cell[6]
    widest = max(right - left for _, _, left, right in made)
    if widest * across > (pitch - margin) * 1000:
        across = (pitch - margin) * 1000 // widest
        along = (along + along * across // cell[3]) // 2
    foot = bottom - (bottom - top - pixels(35 * along)) // 2
    arrows = {2: [], 3: [], 4: []}
    for k, (shapes, wanted, left, right) in enumerate(made):
        middle = (2 * k + 1 - len(made)) * pitch * 500
        for direction, shape in shapes.items():
            arrows[4 if direction in wanted else 3 if take[k] else 2].append(
                [road_point(cell, middle + cut((2 * x - left - right) * across, 2), foot + pixels(y * along))
                 for x, y in shape])
    return [(color, arrows[color]) for color in (2, 3, 4)]


def lane_row(inst, handle, lanes):
    """One lane row as pn_nav.c describes it; lanes are (status, highlight or None, angles)."""
    words, cell, made = ["%d:220:%04x" % (inst, handle)], LANE_CELLS[inst], []
    if not lanes:
        return words
    for status, highlight, angles in lanes:
        wanted = set() if highlight is None else {lane_direction(highlight)}
        directions = {lane_direction(angle) for angle in angles} | wanted or {0}
        shapes = {one: lane_drawing(one, directions) for one in sorted(directions)}
        across = [x for shape in shapes.values() for x, _ in shape]
        made.append((shapes, (wanted or directions) if status else set(), min(across), max(across)))
    best = 2 if any(status == 2 for status, _, _ in lanes) else 1
    take = [status == best for status, _, _ in lanes]
    pitch = max(cell[5], pixels(max(right - left for _, _, left, right in made) * cell[3]) + cell[6])
    pitch = min(pitch, (cell[0] - 3) // len(lanes))
    pieces = lane_pieces(cell, len(lanes), pitch, take)
    item = 0
    for color, shapes in [(color, [shape for one, shape in pieces if one == color]) for color in (3, 5, 4)] \
            + lane_arrows(cell, made, pitch, take):
        words.append("%d:21b:%04x%02x" % (inst, handle, color))
        for shape in shapes:
            points = b"".join(s16(x) + s16(y) for x, y in shape)
            words.append("%d:21d:%04x%04x03%02x%s" % (inst, handle, item, len(shape), points.hex()))
            item += 1
    return words


def lane_words(target, lanes, shown=(0, 0)):
    """The lane cell arguments: cluster (draw the hidden cell, show it, then hide the other) and HUD (one cell,
    redrawn in place; shown or hidden only when the row comes or goes). shown = (cluster cell, HUD shown)."""
    words = []
    if target in ("cluster", "both"):
        if not lanes:
            words += ["0:204:002400", "0:204:002300"]
        else:
            draw = 0x23 if shown[0] == 0x24 else 0x24
            words += lane_row(0, draw, lanes)
            words += ["0:204:%04x01" % draw, "0:204:%04x00" % (0x47 - draw)]
    if target in ("hud", "both"):
        if not lanes:
            words += ["2:204:002400"] if shown[1] else []
        else:
            words += lane_row(2, 0x24, lanes) + ([] if shown[1] else ["2:204:002401"])
    return " ".join(words)


class Lanes(unittest.TestCase):
    def test_lane_cell_messages(self):
        cases = [[(2, 30, ()), (1, 0, ()), (0, -45, ())], [(1, None, (-19,))], [(1, None, ())], [],
                 [(2, 0, (0, 90)), (1, 90, (90, 45)), (0, None, (-90, 0))],
                 [(2, -90, (-90, 180)), (1, None, (-90, 90))],
                 [(2, 165, (165,))] * 8, [(1, 0, (-90, 0, 90, 135))] * 8, [(2, 45, (-45, 45, 170))] * 5]
        for target in nav.TARGETS:
            for shown in ((0, 0), (0x24, 1), (0x23, 0)):
                for lanes in cases:
                    words = ["%d/%s/%s" % (status, "" if best is None else best, ",".join(map(str, angles)))
                             for status, best, angles in lanes] or ["none"]
                    self.assertEqual(core("lanes", target, "shown=%x/%d" % shown, *words).strip(),
                                     lane_words(target, lanes, shown), (target, shown, lanes))

    def test_lane_row_stays_in_its_cell(self):
        """Nothing shows outside a lane cell, and the cluster's loses what touches its first rows."""
        for angles in ((0,), (-90, 0, 90), (-180, -90, 0), (45, 90), (135,), (-170, 170)):
            for count in range(1, 9):
                words = core("lanes", "both", *["2/%d/%s" % (angles[0], ",".join(map(str, angles)))] * count).split()
                self.assertLess(max(map(len, words)), 300)
                for inst, function, data in (word.split(":") for word in words):
                    if function != "21d":
                        continue
                    numbers = [int(data[i:i + 4], 16) for i in range(12, len(data), 4)]
                    width, top, bottom = (283, 3, 39) if inst == "0" else (184, 73, 89)
                    self.assertLess(max(numbers[::2]), width, (angles, count))
                    self.assertTrue(top <= min(numbers[1::2]) and max(numbers[1::2]) <= bottom, (angles, count))

    def test_no_outlines_and_never_the_side_masks(self):
        """The 6WB fills only (outline style 02 draws nothing there); cells 0x21/0x22 darken the picture's sides."""
        for target in nav.TARGETS:
            for words in (core("lanes", target, "2/0", "1/0", "0/0"), core("show", target, 1, "300", "m")):
                for word in words.split():
                    inst, function, data = word.split(":")
                    if function == "21d":
                        self.assertEqual(data[8:10], "03", word)
                    if function in ("204", "20e"):
                        self.assertNotIn(data[:4], ("0021", "0022"), word)
                        self.assertFalse(function == "20e" and data[4:8] in ("0021", "0022"), word)


class Messages(unittest.TestCase):
    def test_distance_beyond_ascii_equals_nbte_nav(self):
        for target in nav.TARGETS:
            for distance, unit in (("1\u00bd", "mi"), ("\u20ac5", "\u0161"), ("\u0661\u0665\u0660", "\u043c"),
                                   ("\U0001F697 9", "m"), ("\u00e9" * 7, "km")):
                self.assertEqual(core("show", target, 2, distance, unit).strip(),
                                 arguments_of(nav.show_messages("right", distance, unit, target)),
                                 (target, distance, unit))

    def test_6wb_shows_what_its_font_draws(self):
        """The 6WB gets UTF-16: Cyrillic, Latin, Greek, Arabic and math signs as they are, the Ukrainian apostrophe
        as U+2019, the rest (emoji, arrows, the hryvnia sign, the soft hyphen) left out: never '?'."""
        cases = (("вул. Шевченка", "вул. Шевченка"), ("Ґудзик Євро", "Ґудзик Євро"),
                 ("Мар\u02bcяна", "Мар\u2019яна"), ("Łódź \u2013 Česká", "Łódź \u2013 Česká"),
                 ("\U0001F697 \u2190A\u00ad x\u20b4y", " A xy"), ("x\u2212\u0661", "x\u2212\u0661"),
                 ("Straße € a?b", "Straße € a?b"))
        for text, shown in cases:
            self.assertEqual(nav.font_text(text), shown, text)
        street = nav.show_messages("right", "150", "m", "cluster", "вул. Шевченка")[-2][2]
        self.assertEqual(street, b"\x00\x1a\x00" + "вул. Шевченка".encode("utf-16-be") + b"\x00\x00")
        for target in nav.TARGETS:
            for unit in ("км", "Шщейяговашщейяговашщейя",
                         "a\u0007b\u007f", "\u2018x\u2019 \u201ey\u201c"):
                self.assertEqual(core("show", target, 2, "1,5", unit).strip(),
                                 arguments_of(nav.show_messages("right", "1,5", unit, target)), (target, unit))

    def test_show_equals_nbte_nav(self):
        for target in nav.TARGETS:
            for arrow in nav.ARROWS:
                for distance, unit in (("150", "m"), ("1.2", "km"), ("1,2", "mi"), ("50", "ft")):
                    self.assertEqual(core("show", target, ARROW_INDEX[arrow], distance, unit).strip(),
                                     arguments_of(nav.show_messages(arrow, distance, unit, target)),
                                     (target, arrow, distance, unit))

    def test_hide_equals_nbte_nav(self):
        for target in nav.TARGETS:
            self.assertEqual(core("hide", target).strip(), arguments_of(nav.hide_messages(target)), target)

    def test_hud_shared_with_the_tachometer_strip(self):
        """The HUD tachometer keeps the top 10 rows (its rpm strip in the twin picture): the arrow, roundabout and
        camera are drawn below them, the twin is neither switched nor hidden; the cluster is drawn as before."""
        env = dict(os.environ, PN_HUD_TOP="10")
        def shared(*arguments):
            return subprocess.run([BIN["core"], *[str(a) for a in arguments]], check=True, env=env,
                                  stdout=subprocess.PIPE).stdout.decode().split()
        for picture in (2, 0, "camera", 3):
            alone = core("show", "hud", picture, "300", "m").split()
            words = shared("show", "hud", picture, "300", "m")
            self.assertTrue(any(w.split(":")[1] == "20e" for w in alone))
            self.assertFalse(any(w.split(":")[1] == "20e" for w in words), picture)
            self.assertNotIn("2:204:001f00", words)
            self.assertIn("2:204:001f01", words)                     # the strip back on after the plane
            for w in words:
                _, function, data = w.split(":")
                if function == "21d" and data.startswith("0020"):
                    n = int(data[10:12], 16)
                    ys = [int(data[12 + 8 * i + 4:12 + 8 * i + 8], 16) for i in range(n)]
                    self.assertTrue(all(10 <= y <= 72 for y in ys), (picture, ys))
            self.assertEqual(shared("show", "cluster", picture, "300", "m"),
                             core("show", "cluster", picture, "300", "m").split())

    def test_distance_update_is_the_two_texts_of_show(self):
        for target in nav.TARGETS:
            whole = core("show", target, 2, "80", "m").split()
            texts = core("show", target, 2, "80", "m", "text").split()
            self.assertEqual(texts, [word for word in whole if word.split(":")[1] == "210"], target)
            self.assertTrue(texts)

    def test_roundabout_ring_exit_arm_and_number(self):
        """A roundabout exit is our own picture (nbte.nav has none): grey ring, white way through, the exit number;
        filled polygons only, inside each HUD picture, and the texts as for an arrow."""
        bounds = {"0": (0, 0, 221, 158), "2": (0, 0, 120, 72)}
        for target in nav.TARGETS:
            for exit_ in ("2@1", "0@2", "4@3", "5@4", "1@2:40", "3@12:-60"):
                words = core("show", target, exit_, "300", "m").split()
                fills = [w.split(":")[2][4:6] for w in words if w.split(":")[1] == "21b"]
                polygons = [w for w in words if w.split(":")[1] == "21d"]
                rest = target != "6wa" and exit_ not in ("4@3", "5@4")      # those two go nearly all the way round
                self.assertEqual("03" in fills, rest, (target, exit_))
                self.assertIn("04", fills, (target, exit_))
                self.assertGreaterEqual(len(polygons), 4 * len(nav.TARGETS[target]), (target, exit_))
                self.assertLess(len(words), 160)
                for word in polygons:
                    inst, _, data = word.split(":")
                    self.assertEqual(data[8:10], "03", word)
                    count = int(data[10:12], 16)
                    self.assertLessEqual(count, 34, word)
                    points = [(int(data[12 + 8 * k:16 + 8 * k], 16), int(data[16 + 8 * k:20 + 8 * k], 16))
                              for k in range(count)]
                    x0, y0, x1, y1 = (6, 0, 200, 120) if target == "6wa" else bounds[inst]
                    for x, y in points:
                        self.assertTrue(x0 <= x <= x1 and y0 <= y <= y1, (target, exit_, word))
                self.assertEqual([w for w in words if w.split(":")[1] == "210"],
                                 [w for w in core("show", target, 2, "300", "m").split() if w.split(":")[1] == "210"])
                self.assertEqual(core("show", target, exit_, "300", "m", "text"),
                                 core("show", target, 2, "300", "m", "text"))

    def test_speed_camera_picture(self):
        """Waze's speed camera alert: our own camera (grey and white convex polygons of up to eight points) where
        the arrow stands, inside each HUD picture, and the distance texts as for an arrow."""
        bounds = {"0": (0, 0, 221, 158), "2": (0, 0, 120, 72)}
        for target in nav.TARGETS:
            words = core("show", target, "camera", "350", "m").split()
            fills = [w.split(":")[2][4:6] for w in words if w.split(":")[1] == "21b"]
            polygons = [w for w in words if w.split(":")[1] == "21d"]
            self.assertEqual(sorted(set(fills)), ["03", "04"], target)
            self.assertEqual(len(polygons), 5 * len(nav.TARGETS[target]), target)
            for word in polygons:
                inst, _, data = word.split(":")
                count = int(data[10:12], 16)
                self.assertIn(count, (4, 8), word)
                self.assertEqual(len(data), 12 + 8 * count, word)
                x0, y0, x1, y1 = (6, 0, 200, 120) if target == "6wa" else bounds[inst]
                for k in range(count):
                    x, y = int(data[12 + 8 * k:16 + 8 * k], 16), int(data[16 + 8 * k:20 + 8 * k], 16)
                    self.assertTrue(x0 <= x <= x1 and y0 <= y <= y1, (target, word))
            self.assertEqual([w for w in words if w.split(":")[1] == "210"],
                             [w for w in core("show", target, 2, "350", "m").split() if w.split(":")[1] == "210"])
            self.assertEqual(core("show", target, "camera", "350", "m", "text"),
                             core("show", target, 2, "350", "m", "text"))

    def test_unknown_target(self):
        self.assertEqual(subprocess.run([BIN["core"], "hide", "roof"], stdout=subprocess.PIPE).returncode, 1)

    def test_tables_are_generated_from_the_drawings(self):
        """arrows/*.svg -> nbte/nav_arrows.py -> the C tables: none of them was left behind or edited by hand."""
        with mock.patch.object(sys, "path", [os.path.join(APP, "tools"), *sys.path]):
            import make_arrows
        with open(nav_arrows.__file__) as source:
            drawn = make_arrows.read_all(), make_arrows.read_digits(), make_arrows.read_lanes()
            self.assertEqual(source.read(), make_arrows.python_table(*drawn))
        for name, text in (("pn_arrows.h", nav.c_header()), ("pn_arrow_ids.h", nav.c_ids())):
            with open(os.path.join(APP, "src", name)) as source:
                self.assertEqual(source.read().strip(), text.strip(), name + ": run python3 tools/make_arrows.py")


def list_line(track):
    """The media list arguments for a kilist.Track (None: the area goes back to the dials), as core_host prints them."""
    return " ".join(kilist.hudsend_command(kilist.track_messages(track)).split()[3:])


def python_lists(stream, chunk):
    """The media list after every `chunk` bytes ("-" = no track), then the off set."""
    session, lines = iap2.Session(), []
    for at in range(0, len(stream), chunk):
        session.feed(stream[at:at + chunk])
        track = session.playing.track()
        lines.append(list_line(track) if track else "-")
    return lines + [list_line(None)]


def packets(*messages):
    return b"".join(iap2.link_packet(message, sequence) for sequence, message in enumerate(messages))


class MediaList(unittest.TestCase):
    def same(self, stream, chunks=(1, 7, 64, 4096)):
        for chunk in chunks:
            self.assertEqual(core("media", chunk, stdin=stream).splitlines(), python_lists(stream, chunk), chunk)

    def test_same_lists_as_python_for_any_split(self):
        self.same(iap2.demo_media_stream())

    def test_texts_beyond_ascii_and_beyond_the_limit(self):
        message = iap2.now_playing_message
        self.same(packets(message("\u0429\u0435\u0434\u0440\u0438\u043a", "\u041b\u0435\u043e\u043d\u0442\u043e\u0432\u0438\u0447", 0, 3),
                          message("\U0001F3B5" * 20, "x" * 80, 1, 3), message("y" + "\U0001F3B5" * 20, "", 2, 3),
                          message("\u00e9" * 40, "z", 1, 3)), chunks=(4096, 5))

    def test_a_byte_that_is_not_utf8_becomes_the_replacement_character(self):
        body = iap2.parameter(iap2.ITEM_TITLE, b"a\xffb\x00")
        stream = packets(iap2.control_message(iap2.NOW_PLAYING_UPDATE, [(iap2.MEDIA_ITEM, body)]))
        self.same(stream, chunks=(4096,))
        self.assertIn("0061fffd0062", core("media", 4096, stdin=stream))

    def test_deltas_and_titles_never_paired_across_messages(self):
        message = iap2.now_playing_message
        self.same(packets(message("One", "A", 0, 3, iap2.PLAYING), message(queue_index=1), message("Two", "B"),
                          message(status=iap2.PAUSED), message("Three", "C", 2, 3), message("Other", "D", 1, 9),
                          message(status=iap2.STOPPED)), chunks=(4096, 11))

    def test_damaged_group_changes_nothing(self):
        broken = iap2.control_message(iap2.NOW_PLAYING_UPDATE, [(iap2.MEDIA_ITEM, b"\x00\x09\x00\x01xy")])
        self.same(packets(iap2.now_playing_message("One", "A", 0, 3), broken), chunks=(4096, 9))

    def test_link_synchronisation_forgets_the_track(self):
        stream = iap2.link_packet(iap2.now_playing_message("One", "A", 0, 3), 0)
        stream += iap2.link_packet(b"", 0, control=iap2.SYN)
        self.assertEqual(core("media", len(stream), stdin=stream).splitlines()[0], "-")


def song_words(text, with_hint=False):
    """The hudsend arguments that put `text` into the HUD's street line ("" clears it), alone or next to an arrow."""
    hud = nav.PROFILES["6wb-hud"]
    line = [hud.text(hud.street, text), hud.visibility(hud.street, bool(text))]
    if not with_hint and text:
        empty = [(0x220, handle.to_bytes(2, "big")) for handle in (hud.plane, hud.twin)]
        line = empty + [hud.text(hud.distance, ""), hud.text(hud.unit, ""), hud.visibility(hud.distance, False),
                        hud.visibility(hud.unit, False)] + line + [hud.visibility(hud.area, True)]
    elif not with_hint:
        line = [hud.visibility(hud.area, False)] + line
    return arguments_of([(hud.instance, function, data) for function, data in line])


class Song(unittest.TestCase):
    """The playing track in the HUD's street line."""

    def test_messages(self):
        for text in ("Autobahn", "\u041e\u0431\u0456\u0439\u043c\u0438", ""):
            for place in ("alone", "hint"):
                self.assertEqual(core("song", "both", place, text).strip(), song_words(text, place == "hint"))
        self.assertEqual(core("song", "cluster", "alone", "Autobahn").strip(), "")
        self.assertEqual(core("song", "6wa", "alone", "Autobahn").strip(), "")

    def test_title_and_artist_together_or_in_turn(self):
        def text(*arguments):
            return core("song-text", *arguments).rstrip("\n")
        self.assertEqual(text("Autobahn", "Kraftwerk", 0, 8), "Autobahn - Kraftwerk")
        self.assertEqual(text("Autobahn", "", 5, 8), "Autobahn")
        self.assertEqual(text("Enjoy the Silence", "Depeche Mode", 3, 8), "Enjoy the Silence")
        self.assertEqual(text("Enjoy the Silence", "Depeche Mode", 4, 8), "Depeche Mode")
        self.assertEqual(text("\u0429" * 30, "", 0, 8), "\u0429" * 24)


class Screen(unittest.TestCase):
    def test_every_state_fits_the_screen(self):
        states = [(0, "both", -1, 0, 0, 0, "", 0, "", -1, 0),
                  (1, "cluster", 3, 0, 0, 0, "", 1, "", -1, 0),
                  (0, "searching", -1, 0, 0, 0, "Displays: hudsend did not run", 0, "", -1, 0),
                  (0, "6WB+HUD", -1, 0, 0, 0, "Displays found: 6WB+HUD?", 0, "", -1, 0),
                  (1, "both", 0, 99999, 99999, 99999, "Display answered (distance)", 1, "x" * 90, 998, 999,
                   3, "12.5", "km", "Rue du Faubourg Saint-Honore, Paris", 1),
                  (1, "both", 0, 1, 1, 0, "", 1, "\u0429\u0435\u0434\u0440\u0438\u043a " * 9, -1, 0),
                  (1, "6wa", 86400, 14, 3, 250, "hudsend did not run", 1, "\U0001F3B5" * 40, 2, 12,
                   5, "1000", "yd", "", 0)]
        for state in states:
            lines = core("screen", *state).split("\n")
            self.assertEqual(len(lines), 12, state)          # seven lines, four button labels, the final newline
            self.assertTrue(lines[7].startswith("Hints: "), lines)
            self.assertTrue(lines[8].startswith("Track on cluster: "), lines)
            for line in lines:
                self.assertLessEqual(len(line), SCREEN_COLUMNS, line)


class Waze(unittest.TestCase):
    """Waze sends no maneuvers over iAP2: the card it draws on the CarPlay screen is read from the pixels. The
    frames in tests/waze are drawn by tools/make_waze_data.py (no real Waze frames are in the repo)."""

    def read(self, path):
        with gzip.open(path, "rb") as frame:
            return subprocess.run([BIN["waze"], "read"], input=frame.read(), check=True,
                                  stdout=subprocess.PIPE).stdout.decode()

    def test_cards_drawn_like_waze(self):
        folder = os.path.join(APP, "tests", "waze")
        with open(os.path.join(folder, "cases.json"), encoding="utf-8") as cases:
            cases = json.load(cases)
        self.assertGreaterEqual(len(cases), 15)
        for case in cases:
            words = self.read(os.path.join(folder, case["name"] + ".ppm.gz")).split("|")
            found = case["found"]
            if found is None:
                self.assertEqual(words[0].strip(), "none", case["name"])
                continue
            if found == "off-route":
                self.assertEqual(words[0].split()[0], "off-route", case["name"])
                continue
            self.assertEqual(words[0].split()[:5], ["card", str(found["layout"]), found["arrow"], found["distance"],
                                                    found["unit"]], case["name"])
            self.assertEqual(words[1], found["road"], case["name"])

    def test_speed_camera_alert_cards(self):
        """The alert card at the bottom left: a speed camera gives its distance, with or without the dock and under
        a turn banner; another alert (not the camera icon) and frames without the card give none."""
        folder = os.path.join(APP, "tests", "waze")
        with open(os.path.join(folder, "cases.json"), encoding="utf-8") as cases:
            cases = json.load(cases)
        self.assertGreaterEqual(sum(1 for case in cases if case.get("camera")), 3)
        for case in cases:
            with gzip.open(os.path.join(folder, case["name"] + ".ppm.gz"), "rb") as frame:
                words = subprocess.run([BIN["waze"], "alert"], input=frame.read(), check=True,
                                       stdout=subprocess.PIPE).stdout.decode().split()
            camera = case.get("camera")
            self.assertEqual(words[:3], ["camera", camera["distance"], camera["unit"]] if camera else ["none"],
                             case["name"])

    def track(self, lines):
        return subprocess.run([BIN["waze"], "track"], input="\n".join(lines).encode() + b"\n", check=True,
                              stdout=subprocess.PIPE).stdout.decode().split("\n")[:-1]

    def test_tracker_confirms_holds_and_settles_the_street(self):
        shown = self.track(["0 right 300 m Main St",          # one frame is not enough
                            "300 right 290 m Main St",         # two in a row: shown
                            "600 left 280 m Oak Rd",           # a stray frame of another arrow changes nothing
                            "900 right 270 m Mian St",         # a misread street once: kept
                            "1200 right 250 m Main St",
                            "1500 -",                          # the card is gone for a moment: held
                            "5000 -",
                            "5600 -"])                         # gone for four seconds: dropped
        self.assertEqual(shown, ["-", "right 290 m|Main St|", "right 290 m|Main St|",
                                 "right 270 m|Main St|", "right 250 m|Main St|", "right 250 m|Main St|",
                                 "right 250 m|Main St|", "-"])

    def test_tracker_off_route_after_two_pills(self):
        shown = self.track(["0 right 300 m Main St", "300 right 290 m Main St",
                            "600 off-route",                   # one pill: the hint stays
                            "900 off-route",                   # two: off the route, no hint
                            "1200 -",                          # a gap keeps the state
                            "1500 left 400 m Oak Rd",          # a card again: back on a route
                            "1800 left 380 m Oak Rd"])
        self.assertEqual(shown, ["-", "right 290 m|Main St|", "right 290 m|Main St|", "off-route", "off-route",
                                 "-", "left 380 m|Oak Rd|"])

    def test_tracker_takes_a_new_street_after_two_frames(self):
        shown = self.track(["0 left 1.2 km Oak Rd", "300 left 1.1 km Oak Rd", "600 left 1.0 km Elm St",
                            "900 left 900 m Elm St"])
        self.assertEqual(shown[2:], ["left 1.0 km|Oak Rd|", "left 900 m|Elm St|"])


    def camera(self, lines):
        return subprocess.run([BIN["waze"], "camera"], input="\n".join(lines).encode() + b"\n", check=True,
                              stdout=subprocess.PIPE).stdout.decode().split("\n")[:-1]

    def test_camera_holds_and_gives_way_to_a_close_turn(self):
        shown = self.camera(["0 - -",
                             "300 350 m -",                    # the alert alone: the camera at once
                             "600 330 m 1.2 km",               # a far turn: the camera stays in front
                             "900 300 m 250 m",                # a close turn comes first
                             "1200 - 900 m",                   # the card is gone: held with its last distance
                             "3400 - 900 m",
                             "3500 - 900 m",                   # 2.5 s after the last alert: dropped
                             "3800 - -"])
        self.assertEqual(shown, ["-", "camera 350 m", "camera 330 m", "-", "camera 300 m", "camera 300 m", "-",
                                 "-"])

    def test_metres_of_waze_distances(self):
        for distance, unit, metres in (("350", "m", 350), ("1,2", "km", 1200), ("1.2", "km", 1200),
                                       ("0.3", "mi", 482), ("800", "ft", 243), ("", "m", -1)):
            out = subprocess.run([BIN["waze"], "metres", distance, unit], check=True,
                                 stdout=subprocess.PIPE).stdout.decode().strip()
            self.assertEqual(out, str(metres), (distance, unit))


class Daemon(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="playnav-run-")
        self.state = os.path.join(self.dir, "state")
        self.sink = os.path.join(self.dir, "sink")
        os.mkdir(self.state)
        self.process = None

    def tearDown(self):
        if self.process and self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        shutil.rmtree(self.dir, ignore_errors=True)

    def start(self, **conf):
        conf.setdefault("sink", self.sink)
        conf.setdefault("song", "off")
        with open(os.path.join(self.dir, "playnav.conf"), "w") as out:
            out.write("".join("%s=%s\n" % item for item in conf.items()))
        self.process = subprocess.Popen([BIN["daemon"], "serve", "--state", self.state, "--dir", self.dir])

    def feed(self, data):
        with open(os.path.join(self.state, "stream"), "ab") as out:
            out.write(data)

    def sent(self):
        if not os.path.exists(self.sink):
            return []
        with open(self.sink) as source:
            return source.read().splitlines()

    def screen(self):
        try:
            with open(os.path.join(self.state, "screen.txt")) as source:
                return source.read()
        except FileNotFoundError:
            return ""

    def wait(self, condition, what, timeout=5):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if condition():
                return
            time.sleep(0.05)
        self.fail("%s; sent %r, screen %r" % (what, self.sent(), self.screen()))

    def test_owner_settings_survive_empty_runtime_and_changed_plugin(self):
        self.start(media="on")
        self.wait(self.screen, "first start")
        self.process.terminate()
        self.process.wait(timeout=5)
        owner = os.path.join(self.state, "owner")
        config = os.path.join(owner, "playnav.conf")
        with open(config) as source:
            original = source.read()
        for name, value in (("off", "1"), ("media", "0"), ("lanes", "0"), ("song", "1")):
            with open(os.path.join(owner, name), "w") as out:
                out.write(value)
        os.unlink(os.path.join(self.state, "screen.txt"))
        os.unlink(os.path.join(self.state, "media"))
        self.start(media="on", target="hud")
        self.wait(self.screen, "restart")
        self.assertTrue(os.path.exists(os.path.join(self.state, "off")))
        self.assertFalse(os.path.exists(os.path.join(self.state, "media")))
        self.assertFalse(os.path.exists(os.path.join(self.state, "lanes")))
        self.assertTrue(os.path.exists(os.path.join(self.state, "song")))
        with open(config) as source:
            self.assertEqual(source.read(), original)

    def test_route_becomes_arrow_then_distance_then_hide(self):
        self.start(target="both")
        steps = list(nav.DEMO_ROUTE)
        stream = iap2.demo_stream(steps[:1])
        self.feed(stream[:11])                                              # half a packet: nothing to show yet
        self.wait(lambda: "Phone: connected" in self.screen(), "no screen")
        self.assertEqual(self.sent(), [])
        self.feed(stream[11:])
        first = steps[0]
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.assertEqual(self.sent()[0], arguments_of(nav.show_messages(first[0], first[1], first[2], "both")))
        tile = os.path.join(self.state, "tile.txt")                       # the main-menu tile (0.7.0)
        self.wait(lambda: os.path.exists(tile) and open(tile).read().startswith(first[0] + "\n%s %s" % first[1:]),
                  "tile.txt without the hint")
        with open(tile) as source:
            self.assertLessEqual(len(source.read().splitlines()[1]), 20)
        hud = os.path.join(self.state, "hud")
        self.assertTrue(os.path.exists(hud), "no HUD claim while the hint is shown")   # apps/hudtach gives way
        self.wait(lambda: "Next: %s, %s %s" % (arrow_text(first[0]), first[1], first[2]) in self.screen()
                  and "Sent 1, failed 0, shown" in self.screen(), "screen without the hint")
        with open(os.path.join(self.state, "off"), "w"):
            pass
        self.wait(lambda: len(self.sent()) == 2, "no hide when switched off")
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("both")))
        self.wait(lambda: "Hints on cluster: off" in self.screen(), "screen still on")
        self.assertFalse(os.path.exists(hud), "HUD claim left after the hide")
        os.unlink(os.path.join(self.state, "off"))
        self.wait(lambda: len(self.sent()) == 3, "no arrow when switched on again")
        self.assertEqual(self.sent()[2], self.sent()[0])
        self.process.send_signal(signal.SIGTERM)
        self.assertEqual(self.process.wait(timeout=5), 0)
        self.assertEqual(self.sent()[3], arguments_of(nav.hide_messages("both")))
        self.assertFalse(os.path.exists(hud), "HUD claim left after the stop")

    def test_waze_picture_becomes_the_hint_when_the_phone_sends_none(self):
        frame = os.path.join(self.dir, "frame.ppm")
        with gzip.open(os.path.join(APP, "tests", "waze", "l0_roundabout_exit2.ppm.gz"), "rb") as source, \
                open(frame, "wb") as out:
            out.write(source.read())
        self.start(target="cluster", waze_frame=frame, waze_poll_ms=100)
        self.feed(packets(route_update(None, 1, source=("Waze", 0))))     # Waze: no maneuvers, only the picture
        self.wait(lambda: "roundabout exit 2" in self.screen(), "no Waze hint on the screen", timeout=8)
        self.wait(lambda: len(self.sent()) >= 1, "nothing sent for the Waze hint")
        waze = os.path.join(self.state, "waze")
        with open(waze) as source:
            self.assertRegex(source.readline(), r"^\d+ hint 0 2 0 ")
        tile = os.path.join(self.state, "tile.txt")                       # the Waze picture reaches the home tile too
        self.wait(lambda: os.path.exists(tile) and open(tile).read().startswith("roundabout\n"),
                  "the Waze hint is not in tile.txt")
        self.process.send_signal(signal.SIGTERM)
        self.assertEqual(self.process.wait(timeout=8), 0)
        self.wait(lambda: not os.path.exists(waze), "the reader outlived the daemon")

    def test_waze_speed_camera_becomes_the_hint(self):
        frame = os.path.join(self.dir, "frame.ppm")
        with gzip.open(os.path.join(APP, "tests", "waze", "alert_camera_uk.ppm.gz"), "rb") as source, \
                open(frame, "wb") as out:
            out.write(source.read())
        self.start(target="cluster", waze_frame=frame, waze_poll_ms=100)
        self.feed(packets(route_update(None, 1, source=("Waze", 0))))
        self.wait(lambda: "speed camera, 350 m" in self.screen(), "no camera on the screen", timeout=8)
        self.wait(lambda: len(self.sent()) >= 1, "nothing sent for the camera")
        with open(os.path.join(self.state, "waze")) as source:
            self.assertRegex(source.readline(), r"^\d+ camera 350 m$")

    def start_waze_reader(self):
        """The daemon with a Waze picture whose hint is on the display: the pid of its picture reader."""
        frame = os.path.join(self.dir, "frame.ppm")
        with gzip.open(os.path.join(APP, "tests", "waze", "l0_roundabout_exit2.ppm.gz"), "rb") as source, \
                open(frame, "wb") as out:
            out.write(source.read())
        self.start(target="cluster", waze_frame=frame, waze_poll_ms=100)
        self.feed(packets(route_update(None, 1, source=("Waze", 0))))
        self.wait(lambda: len(self.sent()) == 1, "nothing sent for the Waze hint", timeout=8)
        return self.readers()[0]

    def readers(self):
        out = subprocess.run(["pgrep", "-P", str(self.process.pid)], stdout=subprocess.PIPE).stdout
        return [int(pid) for pid in out.split()]

    def test_a_hung_waze_reader_does_not_keep_the_hint(self):
        reader = self.start_waze_reader()
        os.kill(reader, signal.SIGSTOP)                                    # as stuck in a screen call: no SIGTERM
        with open(os.path.join(self.state, "off"), "w"):
            pass
        self.wait(lambda: len(self.sent()) == 2, "hints off did not hide the hint", timeout=1.5)
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("cluster")))
        self.wait(lambda: reader not in self.readers(), "the hung reader was not killed", timeout=6)

    def test_a_hung_waze_reader_is_replaced(self):
        reader = self.start_waze_reader()
        os.kill(reader, signal.SIGSTOP)
        self.wait(lambda: len(self.sent()) == 2, "an old reading stayed on the display", timeout=8)
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("cluster")))
        self.wait(lambda: len(self.sent()) == 3, "no hint from a new reader", timeout=25)
        self.assertEqual(self.sent()[2], self.sent()[0])
        self.assertNotIn(reader, self.readers())

    def test_the_hint_of_a_killed_daemon_is_hidden_at_the_next_start(self):
        self.start(target="cluster")
        self.feed(packets(maneuver_update(3, 2), route_update(3, 1, source=("Maps", 1))))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.process.kill()
        self.process.wait()
        os.unlink(os.path.join(self.state, "stream"))
        self.start(target="cluster")
        self.wait(lambda: len(self.sent()) == 2, "the old hint stayed on the display")
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("cluster")))
        self.assertFalse(os.path.exists(os.path.join(self.state, "shown")))

    def test_a_hung_hudsend_does_not_stop_the_daemon(self):
        fake = os.path.join(self.dir, "hudsend")
        with open(fake, "w") as out:
            out.write("#!/bin/sh\nexec sleep 100\n")
        os.chmod(fake, 0o755)
        self.start(target="auto")
        self.wait(lambda: "hudsend did not run" in self.screen(), "the daemon waits for hudsend", timeout=25)
        self.assertEqual(self.readers(), [])

    def test_maps_with_maneuvers_starts_no_picture_reader(self):
        self.start(target="cluster", waze_frame=os.path.join(self.dir, "none.ppm"), waze_poll_ms=100)
        self.feed(packets(maneuver_update(3, 2), route_update(3, 1, source=("Maps", 1))))
        self.wait(lambda: len(self.sent()) == 1, "no arrow from the phone")
        time.sleep(0.5)
        self.assertFalse(os.path.exists(os.path.join(self.state, "waze")))

    def start_in_plugins(self, diag, **conf):
        """Like start, with PlayNav in a plugins folder of its own: <dir>/plugins/PlayNav, Diag next to it or not."""
        plugins = os.path.join(self.dir, "plugins")
        own = os.path.join(plugins, "PlayNav")
        os.makedirs(own)
        if diag:
            os.makedirs(os.path.join(plugins, "Diag"))
            with open(os.path.join(plugins, "Diag", "nbtapp.ini"), "w") as out:
                out.write("title=Diag\naudience=admin\n")
        conf.setdefault("sink", self.sink)
        conf.setdefault("song", "off")
        conf.setdefault("record_dir", os.path.join(self.dir, "record"))
        with open(os.path.join(own, "playnav.conf"), "w") as out:
            out.write("".join("%s=%s\n" % item for item in conf.items()))
        self.process = subprocess.Popen([BIN["daemon"], "serve", "--state", self.state, "--dir", own])

    def off_ramp(self):
        """ManeuverUpdate of maneuver 3: an off-ramp (type 8), with the road after it."""
        return iap2.control_message(iap2.MANEUVER_UPDATE, [(iap2.MANEUVER_INDEX, (3).to_bytes(2, "big")),
                                                           (iap2.MANEUVER_TYPE, bytes([8])),
                                                           (4, "Secret Street".encode() + b"\0")])

    def test_a_maneuver_without_its_own_arrow_is_recorded_once_with_a_frame(self):
        frame = os.path.join(self.dir, "frame.ppm")
        with gzip.open(os.path.join(APP, "tests", "waze", "l0_roundabout_exit2.ppm.gz"), "rb") as source, \
                open(frame, "wb") as out:
            out.write(source.read())
        self.start_in_plugins(True, target="cluster", waze_frame=frame, street="on")
        self.feed(packets(self.off_ramp(), route_update(3, 1, source=("Maps", 1))))
        record = os.path.join(self.dir, "record", "maneuvers.log")
        self.wait(lambda: os.path.exists(record), "no record of the off-ramp")
        self.feed(packets(maneuver_update(4, 2), route_update(4, 1), self.off_ramp(), route_update(3, 1)))
        picture = os.path.join(self.state, "unknown-1.txt")
        self.wait(lambda: os.path.exists(picture), "no frame with the record")
        time.sleep(0.6)
        with open(record) as source:
            lines = source.read().splitlines()
        self.assertEqual(len(lines), 1, lines)                             # once per type; the right turn is known
        self.assertRegex(lines[0], r"^\d+ type=8 \(off ramp\) angle=- params=3=8 4:14b drawn=exit right "
                                   r"distance=300m lanes=- source=Maps$")
        self.assertNotIn("Secret", lines[0])                              # road names say where the car is
        with open(picture) as source:
            note = source.readline()
            data = base64.b64decode(source.read())
        self.assertTrue(note.startswith("# PlayNav: a CarPlay frame"))
        self.assertTrue(data.startswith(b"P6\n480 180\n255\n"), data[:20])
        self.assertEqual(len(data), len(b"P6\n480 180\n255\n") + 480 * 180 * 3)

    def test_nothing_is_recorded_without_diag(self):
        self.start_in_plugins(False, target="cluster")
        self.feed(packets(self.off_ramp(), route_update(3, 1, source=("Maps", 1))))
        self.wait(lambda: len(self.sent()) == 1, "no arrow for the off-ramp")
        time.sleep(0.6)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "record")))
        self.assertFalse(os.path.exists(os.path.join(self.state, "unknown-1.txt")))

    def test_cluster_only_leaves_the_hud_alone(self):
        self.start(target="cluster")
        self.feed(iap2.demo_stream(list(nav.DEMO_ROUTE)[:1]))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.assertFalse(os.path.exists(os.path.join(self.state, "hud")))

    def test_whole_demo_route_matches_the_python_session(self):
        self.start(target="cluster")
        stream = iap2.demo_stream()
        expected, shown = [], None
        for hint in iap2.Session().feed(stream):
            if hint is None or hint == shown:
                continue
            words = arguments_of(nav.show_messages(*hint, "cluster")).split()
            if shown and shown[0] == hint[0]:
                words = [word for word in words if word.split(":")[1] == "210"]
            expected.append(" ".join(words))
            shown = hint
        packets, at = [], 0
        while at < len(stream):                                             # one link packet per poll of the daemon
            size = int.from_bytes(stream[at + 2:at + 4], "big")
            packets.append(stream[at:at + size])
            at += size
        for packet in packets:
            before = len(self.sent())
            self.feed(packet)
            time.sleep(0.45)
            self.assertLessEqual(len(self.sent()) - before, 1)
        self.wait(lambda: len(self.sent()) >= len(expected), "hints missing")
        self.assertEqual(self.sent(), expected)

    def test_stale_phone_hides_the_hint(self):
        self.start(target="hud", stale_s=1)
        self.feed(iap2.demo_stream(list(nav.DEMO_ROUTE)[:1]))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.wait(lambda: len(self.sent()) == 2, "no hide after the phone went silent")
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("hud")))

    def test_stream_file_started_over_is_read_again(self):
        self.start(target="cluster")
        steps = list(nav.DEMO_ROUTE)
        self.feed(iap2.demo_stream(steps[:1]))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        with open(os.path.join(self.state, "stream"), "wb"):                # the writer starts the file over
            pass
        time.sleep(0.5)
        self.feed(iap2.demo_stream(steps[3:4]))
        self.wait(lambda: len(self.sent()) == 2, "the new file was not read")

    def test_media_list_is_off_by_default(self):
        self.start()
        self.feed(iap2.demo_media_stream()[:120])
        self.wait(lambda: self.screen(), "no screen")
        time.sleep(0.6)
        self.assertEqual(self.sent(), [])

    def test_media_list_follows_the_track_and_goes_away_at_stop(self):
        self.start(media="on")
        host = "-H ca@102 "
        tracks = [kilist.Track("Autobahn", "Kraftwerk", 0, 4), kilist.Track("Blue Monday", "New Order", 1, 4, "Autobahn")]
        self.feed(iap2.link_packet(iap2.now_playing_message("Autobahn", "Kraftwerk", 0, 4, iap2.PLAYING), 0))
        self.wait(lambda: self.sent() == [host + list_line(tracks[0])], "the first track was not shown")
        self.feed(iap2.link_packet(iap2.now_playing_message("Blue Monday", "New Order", 1, 4), 1))
        self.wait(lambda: self.sent()[1:] == [host + list_line(tracks[1])], "the second track was not shown")
        subprocess.run([BIN["daemon"], "stop", "--state", self.state], check=True, stdout=subprocess.PIPE)
        self.assertEqual(self.sent()[2:], [host + list_line(None)])

    def test_media_switch_file_and_the_track_on_the_screen(self):
        self.start()
        self.feed(iap2.link_packet(iap2.now_playing_message("Autobahn", "Kraftwerk", 0, 4, iap2.PLAYING), 0))
        self.wait(lambda: "Media list: off" in self.screen(), "the screen does not say the list is off")
        self.assertEqual(self.sent(), [])
        open(os.path.join(self.state, "media"), "w").close()                # what the screen's button does
        self.wait(lambda: len(self.sent()) == 1, "the switch did not show the track")
        self.wait(lambda: "Track 1/4: Autobahn" in self.screen(), "no track line")
        os.unlink(os.path.join(self.state, "media"))
        self.wait(lambda: self.sent()[1:] == ["-H ca@102 " + list_line(None)], "the switch did not clear the list")

    def playing(self, title, artist, sequence=0):
        self.feed(iap2.link_packet(iap2.now_playing_message(title, artist, 0, 4, iap2.PLAYING), sequence))

    def test_song_on_the_hud_for_song_s(self):
        """A new title takes the empty HUD for song_s seconds, once; the tachometer is asked to give way meanwhile."""
        self.start(song="on", song_s=2)
        self.playing("Autobahn", "Kraftwerk")
        self.wait(lambda: self.sent() == [song_words("Autobahn - Kraftwerk")], "no track on the HUD")
        self.assertTrue(os.path.exists(os.path.join(self.state, "hud")))
        self.assertIn("Track on HUD: on", self.screen())
        self.wait(lambda: self.sent()[1:] == [song_words("")], "the track did not go")
        for name in ("hud", "shown"):
            self.wait(lambda: not os.path.exists(os.path.join(self.state, name)), name + " left")
        self.playing("Autobahn", "Kraftwerk", 1)
        time.sleep(0.6)
        self.assertEqual(len(self.sent()), 2)

    def test_song_next_to_the_arrow(self):
        """The arrow stays and only the street line changes; without the arrow the line stays alone."""
        self.start(song="on", song_s=3, target="hud")
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: self.sent() == [self.right_150("hud")], "no arrow")
        self.playing("Autobahn", "Kraftwerk", 1)
        self.wait(lambda: self.sent()[1:] == [song_words("Autobahn - Kraftwerk", True)], "no track")
        self.wait(lambda: self.sent()[2:] == [song_words("", True)], "the track did not go")
        self.assertTrue(os.path.exists(os.path.join(self.state, "hud")))

    def test_song_leaves_the_hud_for_the_bmw_navigation_and_at_stop(self):
        self.start(song="on", song_s=60)
        self.playing("Autobahn", "")
        self.wait(lambda: self.sent() == [song_words("Autobahn")], "no track")
        open(os.path.join(self.state, "yield"), "w").close()
        self.wait(lambda: self.sent()[1:] == [song_words("")], "the track stayed over the BMW navigation")
        os.unlink(os.path.join(self.state, "yield"))
        self.playing("Neon Lights", "", 1)
        self.wait(lambda: self.sent()[-1] == song_words("Neon Lights"), "no second track")
        subprocess.run([BIN["daemon"], "stop", "--state", self.state], check=True, stdout=subprocess.PIPE)
        self.assertEqual(self.sent()[-1], song_words(""))

    def test_no_song_without_a_6wb_hud(self):
        self.start(song="on", target="cluster")
        self.playing("Autobahn", "Kraftwerk")
        self.wait(lambda: "Track on HUD: on" in self.screen(), "no screen")
        time.sleep(0.6)
        self.assertEqual(self.sent(), [])
        self.assertFalse(os.path.exists(os.path.join(self.state, "hud")))

    def test_media_updates_without_a_title_are_counted_on_the_screen(self):
        self.start(media="on")
        self.wait(lambda: "Media list: on, no track" in self.screen(), "no line before the first update")
        self.feed(iap2.link_packet(iap2.now_playing_message("", "", 0, 4, iap2.PLAYING), 0))
        self.wait(lambda: "Media list: no track, updates: 1" in self.screen(), "the update is not counted")

    def test_media_list_failure_is_named_on_the_screen_and_logged_once(self):
        self.start(media="on", sink="")
        self.feed(iap2.link_packet(iap2.now_playing_message("Autobahn", "Kraftwerk", 0, 4, iap2.PLAYING), 0))
        self.wait(lambda: "Media list: not sent (-1)" in self.screen(), "the failure is not on the screen")
        time.sleep(3.5)                                                     # one more try
        with open(os.path.join(self.state, "playnav.log")) as log:
            self.assertEqual(log.read().count("media list: hudsend did not run"), 1)

    def fake_hudsend(self, cluster_6wb, cluster_6wa=3, hud=3):
        """A hudsend in the plugin dir that answers the target=auto probes with these exit codes (0 answered,
        1 refused, 3 no answer) and logs its arguments; the hints themselves still go to the sink."""
        self.probes = os.path.join(self.dir, "probes")
        path = os.path.join(self.dir, "hudsend")
        with open(path, "w") as out:
            out.write("#!/bin/sh\necho \"$*\" >> '%s'\ncase \"$*\" in\n"
                      "  *0:C04:6:001F01*) echo 'inst 0 fkt c04: ResultAck 00 1f 01 00 dd 00 9e'; exit %d ;;\n"
                      "  *0:C04:6:0005*) exit %d ;;\n  *2:C04:6:001F01*) exit %d ;;\nesac\nexit 0\n"
                      % (self.probes, cluster_6wb, cluster_6wa, hud))
        os.chmod(path, 0o755)

    def probed(self):
        if not os.path.exists(getattr(self, "probes", "")):
            return []
        with open(self.probes) as source:
            return [line.split()[-1] for line in source.read().splitlines()]

    def displays(self):
        try:
            with open(os.path.join(self.state, "displays")) as source:
                return source.read()
        except FileNotFoundError:
            return None

    def auto_route(self, target, label):
        self.feed(iap2.demo_stream(list(nav.DEMO_ROUTE)[:1]))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        first = list(nav.DEMO_ROUTE)[0]
        self.assertEqual(self.sent()[0], arguments_of(nav.show_messages(first[0], first[1], first[2], target)))
        self.wait(lambda: "(%s)" % label in self.screen(), "the screen does not name the displays")
        self.assertEqual(self.displays(), target)

    def test_auto_finds_a_6wb_cluster_without_a_hud(self):
        self.fake_hudsend(cluster_6wb=0, hud=3)
        self.start(target="auto")
        self.auto_route("cluster", "6WB")
        self.assertEqual(self.probed(), ["0:C04:6:001F01", "2:C04:6:001F01"])
        self.assertFalse(os.path.exists(os.path.join(self.state, "hud")), "HUD claimed without a HUD")

    def test_auto_finds_the_cluster_and_the_hud(self):
        self.fake_hudsend(cluster_6wb=0, hud=0)
        self.start()                                                        # auto is the default
        self.auto_route("both", "6WB+HUD")

    def test_auto_finds_a_6wa_cluster(self):
        self.fake_hudsend(cluster_6wb=1, cluster_6wa=0)
        self.start(target="auto")
        self.auto_route("6wa", "6WA")
        self.assertEqual(self.probed(), ["0:C04:6:001F01", "0:C04:6:0005"])     # a 6WA car: no HUD asked

    def test_auto_a_refusing_cluster_counts_as_6wb_and_is_asked_again(self):
        self.fake_hudsend(cluster_6wb=1, cluster_6wa=1, hud=3)              # there, but no handles yet
        self.start(target="auto", detect_s=1)
        self.auto_route("cluster", "6WB")
        self.wait(lambda: len(self.probed()) >= 6, "not asked again")

    def test_auto_without_displays_sends_nothing_and_looks_again(self):
        self.fake_hudsend(cluster_6wb=3, hud=3)
        self.start(target="auto", detect_s=1)
        self.feed(iap2.demo_stream(list(nav.DEMO_ROUTE)[:1]))
        self.wait(lambda: "(none)" in self.screen(), "the screen does not say no display")
        self.assertEqual(self.sent(), [])
        self.assertIsNone(self.displays())
        self.fake_hudsend(cluster_6wb=0, hud=0)                             # the displays woke up
        self.wait(lambda: len(self.sent()) == 1, "no arrow once the displays answered")
        self.assertEqual(self.displays(), "both")

    def test_auto_finds_a_cluster_that_woke_up_after_the_hud(self):
        self.fake_hudsend(cluster_6wb=3, hud=0)
        self.start(target="auto", detect_s=1)
        self.wait(lambda: self.displays() == "hud", "the HUD was not found")
        self.fake_hudsend(cluster_6wb=0, hud=0)
        self.wait(lambda: self.displays() == "both", "the cluster was not asked again")

    def test_auto_asks_for_a_missing_hud_only_a_few_times(self):
        self.fake_hudsend(cluster_6wb=0, hud=3)
        self.start(target="auto", detect_s=1)
        self.wait(lambda: len(self.probed()) == 6, "not asked twice more")
        time.sleep(2.5)
        self.assertEqual(len(self.probed()), 6)

    def test_auto_checks_a_saved_hud_only_result(self):
        self.fake_hudsend(cluster_6wb=0, hud=0)
        with open(os.path.join(self.state, "displays"), "w") as out:
            out.write("hud")
        self.start(target="auto", detect_s=1)
        self.wait(lambda: self.displays() == "both", "the saved result was not checked")

    def test_auto_uses_the_displays_found_last_time(self):
        self.fake_hudsend(cluster_6wb=3, hud=3)
        with open(os.path.join(self.state, "displays"), "w") as out:
            out.write("hud")
        self.start(target="auto")
        self.auto_route("hud", "HUD")
        self.assertEqual(self.probed(), [])

    def test_a_named_target_is_not_probed(self):
        self.fake_hudsend(cluster_6wb=3, hud=3)
        self.start(target="cluster")
        self.feed(iap2.demo_stream(list(nav.DEMO_ROUTE)[:1]))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.assertEqual(self.probed(), [])

    def link(self, *messages):
        """Appends the messages as link packets, numbered on from the last call."""
        self.sequence = getattr(self, "sequence", 0)
        for message in messages:
            self.feed(iap2.link_packet(message, self.sequence))
            self.sequence += 1

    def right_150(self, target="cluster"):
        return arguments_of(nav.show_messages("right", "150", "m", target))

    def test_gap_keeps_the_hint_for_grace_s_then_hides(self):
        self.start(target="cluster", grace_s=2)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: self.sent() == [self.right_150()], "no arrow")
        self.link(route_update(None, state=5))                              # rerouting: no maneuver list
        self.wait(lambda: "Phone: rerouting" in self.screen(), "the screen does not say rerouting")
        time.sleep(1)
        self.assertEqual(len(self.sent()), 1, "hidden inside the grace time")
        self.wait(lambda: self.sent()[1:] == [arguments_of(nav.hide_messages("cluster"))], "no hide after grace_s")

    def test_a_route_back_inside_the_grace_time_is_not_hidden(self):
        self.start(target="cluster", grace_s=3)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.link(route_update(None, state=0))
        time.sleep(0.6)
        self.link(maneuver_update(4, 1), route_update(4, distance="900"))
        self.wait(lambda: len(self.sent()) == 2, "no new arrow")
        self.assertEqual(self.sent()[1], arguments_of(nav.show_messages("left", "900", "m", "cluster")))
        time.sleep(3.2)
        self.assertEqual(len(self.sent()), 2, "hidden although the route came back")

    def test_street_default_off(self):
        self.start(target="both")
        self.link(maneuver_update(1, 2, "Main"), route_update(1, distance="150"))
        self.wait(lambda: self.sent() == [self.right_150("both")], "default calls changed")

    def test_street_on_cluster_and_clear_without_arrow_change(self):
        self.start(target="both", street="on")
        road = "Café €" + "x" * 30
        self.link(maneuver_update(1, 2, road), route_update(1, distance="150"))
        expected = arguments_of(nav.show_messages("right", "150", "m", "both", street=road))
        self.wait(lambda: self.sent() == [expected], "wrong street or HUD calls")
        self.link(maneuver_update(2, 2), route_update(2, distance="150"))
        self.wait(lambda: len(self.sent()) == 2, "old street still visible")
        self.assertIn("0:210:001a000000 0:204:001a00", self.sent()[1])
        self.link(route_update(2, state=2))
        self.wait(lambda: self.sent()[2:] == [arguments_of(nav.hide_messages("both", street=True))], "no clear")

    def test_street_ignored_on_6wa(self):
        self.start(target="6wa", street="on")
        self.link(maneuver_update(1, 2, "Main"), route_update(1, distance="150"))
        self.wait(lambda: self.sent() == [self.right_150("6wa")], "unexpected 6WA street calls")

    def test_arrival_hides_at_once(self):
        self.start(target="cluster", grace_s=60)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.link(route_update(1, state=2, distance="150"))
        self.wait(lambda: self.sent()[1:] == [arguments_of(nav.hide_messages("cluster"))], "no hide at arrival")

    def test_a_maneuver_named_before_its_description_keeps_the_old_arrow(self):
        self.start(target="cluster", wait_s=30)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.link(route_update(2, distance="800"))                         # maneuver 2 is not described yet
        self.wait(lambda: "next maneuver" in self.screen(), "the screen does not say it waits")
        time.sleep(0.5)
        self.assertEqual(len(self.sent()), 1, "the old arrow got the new distance or went away")
        self.link(maneuver_update(2, 1))
        self.wait(lambda: len(self.sent()) == 2, "no arrow once the maneuver was described")
        self.assertEqual(self.sent()[1], arguments_of(nav.show_messages("left", "800", "m", "cluster")))

    def test_waiting_too_long_hides(self):
        self.start(target="cluster", wait_s=1, grace_s=60)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        self.link(route_update(2, distance="800"))
        self.wait(lambda: len(self.sent()) == 2, "no hide after wait_s")
        self.assertEqual(self.sent()[1], arguments_of(nav.hide_messages("cluster")))

    def test_the_end_of_the_iap2_process_hides_at_once(self):
        proc = os.path.join(self.dir, "proc")
        os.makedirs(os.path.join(proc, "4242"))
        os.makedirs(os.path.join(proc, "self"))
        with open(os.path.join(proc, "4242", "exefile"), "w") as out:
            out.write("/opt/conn/bin/carplay/mm-ipod\n")
        self.start(target="cluster", session_process="mm-ipod", proc=proc, grace_s=60)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        time.sleep(2.5)                                                     # seen running at least once
        shutil.rmtree(os.path.join(proc, "4242"))
        self.wait(lambda: self.sent()[1:] == [arguments_of(nav.hide_messages("cluster"))],
                  "no hide when the iAP2 process ended", timeout=5)
        self.wait(lambda: "Next: -" in self.screen(), "the route was not forgotten")

    def test_media_updates_do_not_keep_a_dead_route_alive(self):
        self.start(target="cluster", stale_s=2, grace_s=60)
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        for n in range(8):                                                  # only the track moves on
            self.link(iap2.now_playing_message("Song %d" % n, "A", 0, 3))
            time.sleep(0.4)
            if len(self.sent()) > 1:
                break
        self.assertEqual(self.sent()[1:], [arguments_of(nav.hide_messages("cluster"))],
                         "the hint stayed while only media came in")

    def test_an_old_stream_is_skipped_when_the_iap2_process_is_not_running(self):
        proc = os.path.join(self.dir, "proc")
        os.makedirs(os.path.join(proc, "self"))
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))   # left by an earlier session
        self.start(target="cluster", session_process="mm-ipod", proc=proc)
        self.wait(lambda: "Phone:" in self.screen(), "no screen")
        time.sleep(0.6)
        self.assertEqual(self.sent(), [], "an old route was shown")
        self.link(maneuver_update(4, 1), route_update(4, distance="900"))   # the new session writes on
        self.wait(lambda: self.sent() == [arguments_of(nav.show_messages("left", "900", "m", "cluster"))],
                  "nothing shown from the new bytes")

    def test_an_old_stream_is_read_while_the_iap2_process_runs(self):
        proc = os.path.join(self.dir, "proc")
        os.makedirs(os.path.join(proc, "4242"))
        with open(os.path.join(proc, "4242", "exefile"), "w") as out:
            out.write("/opt/conn/bin/carplay/mm-ipod\n")
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))   # the daemon restarted mid-route
        self.start(target="cluster", session_process="mm-ipod", proc=proc)
        self.wait(lambda: self.sent() == [self.right_150()], "the current route was not picked up")

    def test_bmw_navigation_takes_the_cluster(self):
        self.start(target="cluster")
        self.link(maneuver_update(1, 2), route_update(1, distance="150"))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        open(os.path.join(self.state, "yield"), "w").close()
        self.wait(lambda: self.sent()[1:] == [arguments_of(nav.hide_messages("cluster"))], "no hide for BMW nav")
        self.wait(lambda: "BMW nav" in self.screen(), "the screen does not say why")
        os.unlink(os.path.join(self.state, "yield"))
        self.wait(lambda: self.sent()[2:] == [self.right_150()], "no arrow after BMW nav")

    def test_lane_row_follows_the_arrow(self):
        self.start(target="both")
        self.link(maneuver_update(1, 2), lane_guidance(1, lane_information(0, 0), lane_information(1, 2, (90,))),
                  route_update(1, distance="150", lane_index=1))
        self.wait(lambda: len(self.sent()) == 2, "no lane row")
        self.assertEqual(self.sent(), [self.right_150("both"), lane_words("both", [(0, None, ()), (2, None, (90,))])])
        self.wait(lambda: ".* Onto:" in self.screen() or "Lanes: .*" in self.screen(), "no lanes on the screen")
        self.link(lane_guidance(1, lane_information(0, 2), lane_information(1, 2, (90,))))     # the row changes
        self.wait(lambda: len(self.sent()) == 3, "no new lane row")
        self.assertEqual(self.sent()[2], lane_words("both", [(2, None, ()), (2, None, (90,))], shown=(0x24, 1)))
        self.link(route_update(1, distance="150", lane_index=1, lanes_showing=0))   # hidden before the turn: kept
        time.sleep(1.0)
        self.assertEqual(len(self.sent()), 3, "the row went before the turn")
        self.link(maneuver_update(2, 2), route_update(2, distance="150", lanes_showing=0))  # the turn passed
        self.wait(lambda: self.sent()[3:] == [lane_words("both", [], shown=(0x23, 1))], "the row did not go")
        self.process.send_signal(signal.SIGTERM)
        self.assertEqual(self.process.wait(timeout=5), 0)
        self.assertEqual(self.sent()[4:], [arguments_of(nav.hide_messages("both"))])

    def test_lane_switch(self):
        """The screen's button removes and creates the state file "lanes"; lanes=off only sets the first state."""
        self.start(target="cluster", lanes="off")
        self.link(maneuver_update(1, 2), lane_guidance(1, lane_information(0, 1)),
                  route_update(1, distance="150", lane_index=1))
        self.wait(lambda: len(self.sent()) == 1, "no arrow")
        time.sleep(0.6)
        self.assertEqual(self.sent(), [self.right_150()])
        self.assertIn("Lanes: off", self.screen())
        open(os.path.join(self.state, "lanes"), "w").close()
        self.wait(lambda: self.sent()[1:] == [lane_words("cluster", [(1, None, ())])], "no lane row")
        self.wait(lambda: "Lanes: on" in self.screen(), "the label did not follow")
        os.unlink(os.path.join(self.state, "lanes"))
        self.wait(lambda: self.sent()[2:] == [lane_words("cluster", [])], "the row did not go")

    def test_status_and_stop(self):
        self.start()
        self.wait(lambda: self.screen(), "no screen")
        status = subprocess.run([BIN["daemon"], "status", "--state", self.state], stdout=subprocess.PIPE)
        self.assertEqual(status.returncode, 0)
        self.assertIn("Hints on cluster: on", status.stdout.decode())
        subprocess.run([BIN["daemon"], "stop", "--state", self.state], check=True, stdout=subprocess.PIPE)
        self.assertEqual(self.process.wait(timeout=5), 0)
        self.assertEqual(subprocess.run([BIN["daemon"], "status", "--state", self.state],
                                        stdout=subprocess.PIPE).returncode, 1)


    @unittest.skipUnless(os.path.exists("/bin/ksh"), "the wrapper is a ksh script, as on the head unit")
    def test_hook_wrapper_runs_the_binary_with_the_library_first(self):
        """hook-on on a host: the copy and the wrapper (the path manager link exists only on QNX)."""
        library = os.path.join(self.dir, "libpnhook.so")
        binary = os.path.join(self.dir, "mm-ipod")
        with open(library, "w"):
            pass
        with open(os.path.join(self.dir, "playnav.conf"), "w") as conf:
            conf.write("hook_binary=%s\n" % binary)

        def run(command):
            return subprocess.run([BIN["daemon"], command, "--state", self.state, "--dir", self.dir],
                                  stdout=subprocess.PIPE)

        self.assertEqual(run("hook-status").returncode, 1)
        self.assertEqual(run("hook-on").returncode, 1)                      # nothing to wrap yet
        shutil.copy(BIN["core"], binary)
        on = run("hook-on")
        self.assertEqual(on.returncode, 0, on.stdout)
        self.assertEqual(run("hook-status").returncode, 0)
        wrapper = os.path.join(self.state, "hook", "mm-ipod.sh")
        environment = dict(os.environ, LD_PRELOAD="/other.so")
        environment.pop("DYLD_INSERT_LIBRARIES", None)
        shown = subprocess.run([wrapper, "show", "cluster", "1", "300", "m"], stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL, env=environment)
        self.assertEqual(shown.stdout.decode(), core("show", "cluster", 1, "300", "m"))     # the copy ran, with arguments
        with open(wrapper) as source:
            script = source.read()
        self.assertIn("L=%s\n" % library, script)
        self.assertIn("export LD_PRELOAD=$L${LD_PRELOAD:+:$LD_PRELOAD}", script)
        self.assertIn("PNHOOK_STREAM=%s/stream" % self.state, script)
        os.unlink(library)                                                  # no library: nothing to switch on
        os.unlink(wrapper)
        self.assertEqual(run("hook-on").returncode, 1)
        self.assertFalse(os.path.exists(wrapper))

    def test_screen_says_when_the_hook_is_off(self):
        binary = os.path.join(self.dir, "mm-ipod")
        shutil.copy(BIN["core"], binary)
        with open(os.path.join(self.dir, "libpnhook.so"), "w"):
            pass
        self.start(hook="off", hook_binary=binary)
        self.wait(lambda: "Phone: no data, hook off" in self.screen(), "no hook line")
        subprocess.run([BIN["daemon"], "hook-on", "--state", self.state, "--dir", self.dir], check=True,
                       stdout=subprocess.PIPE)
        self.wait(lambda: "Phone: no data yet" in self.screen(), "the screen did not see the hook")

    def test_screen_button_turns_the_hook_over(self):
        """the file hook-flip (no button since 0.5.3, the hook follows the hints) still flips the hook"""
        binary = os.path.join(self.dir, "mm-ipod")
        shutil.copy(BIN["core"], binary)
        with open(os.path.join(self.dir, "libpnhook.so"), "w"):
            pass
        self.start(hook="off", hook_binary=binary)
        self.wait(lambda: "Phone: no data, hook off" in self.screen(), "no hook line")
        flip = os.path.join(self.state, "hook-flip")
        wrapper = os.path.join(self.state, "hook", "mm-ipod.sh")
        open(flip, "w").close()
        self.wait(lambda: os.path.exists(wrapper) and not os.path.exists(flip), "the button did not turn the hook on")
        self.wait(lambda: "Phone: no data yet" in self.screen(), "the screen did not see the hook")
        open(flip, "w").close()
        self.wait(lambda: not os.path.exists(wrapper) and not os.path.exists(flip), "the button did not turn it off")
        self.wait(lambda: "Phone: no data, hook off" in self.screen(), "the screen still says the hook is on")

    def test_hook_follows_the_hints_switch(self):
        """hook=auto (default): hints on put the hook in, the Hints button (file "off") takes it out and back"""
        binary = os.path.join(self.dir, "mm-ipod")
        shutil.copy(BIN["core"], binary)
        with open(os.path.join(self.dir, "libpnhook.so"), "w"):
            pass
        self.start(hook_binary=binary)
        wrapper = os.path.join(self.state, "hook", "mm-ipod.sh")
        self.wait(lambda: os.path.exists(wrapper), "hints on but no hook")
        self.wait(lambda: "Hints: on" in self.screen(), "no button label")
        off = os.path.join(self.state, "off")
        open(off, "w").close()
        self.wait(lambda: not os.path.exists(wrapper), "hints off but the hook stayed")
        self.wait(lambda: "Hints: off" in self.screen(), "the label did not follow")
        os.unlink(off)
        self.wait(lambda: os.path.exists(wrapper), "hints on again but no hook")

    def test_hook_after_the_iap2_process_asks_to_reconnect(self):
        """hints on while mm-ipod already runs from the stock binary: the screen asks to reconnect the phone until
        that process ends"""
        binary = os.path.join(self.dir, "mm-ipod")
        shutil.copy(BIN["core"], binary)
        with open(os.path.join(self.dir, "libpnhook.so"), "w"):
            pass
        proc = os.path.join(self.dir, "proc")
        os.makedirs(os.path.join(proc, "4242"))
        with open(os.path.join(proc, "4242", "exefile"), "w") as out:
            out.write(binary + "\n")
        self.start(hook_binary=binary, session_process="mm-ipod", proc=proc)
        self.wait(lambda: "Phone: reconnect" in self.screen(), "no reconnect note")
        shutil.rmtree(os.path.join(proc, "4242"))
        self.wait(lambda: "Phone: reconnect" not in self.screen(), "the note stayed after mm-ipod ended",
                  timeout=5)

    def test_hook_off_removes_the_wrapper(self):
        binary = os.path.join(self.dir, "mm-ipod")
        shutil.copy(BIN["core"], binary)
        with open(os.path.join(self.dir, "libpnhook.so"), "w"):
            pass
        with open(os.path.join(self.dir, "playnav.conf"), "w") as conf:
            conf.write("hook=on\nhook_binary=%s\nsink=%s\n" % (binary, self.sink))
        self.process = subprocess.Popen([BIN["daemon"], "serve", "--state", self.state, "--dir", self.dir])
        wrapper = os.path.join(self.state, "hook", "mm-ipod.sh")
        self.wait(lambda: os.path.exists(wrapper), "hook=on wrote no wrapper")     # the daemon switches it on at start
        off = subprocess.run([BIN["daemon"], "hook-off", "--state", self.state, "--dir", self.dir],
                             stdout=subprocess.PIPE)
        self.assertEqual(off.returncode, 0)
        self.assertFalse(os.path.exists(wrapper))
        self.assertTrue(os.path.exists(os.path.join(self.state, "hook", "mm-ipod")))


DETECT = bytes.fromhex("ff550200ee10")
CONTROL_SESSION, OTHER_SESSION = 10, 11
SYN_PAYLOAD = struct.pack(">BBHHHBB", 1, 5, 4096, 1000, 100, 3, 3) + bytes([CONTROL_SESSION, 0, 1, OTHER_SESSION, 2, 1])
GUIDANCE = (iap2.ROUTE_GUIDANCE_UPDATE, iap2.MANEUVER_UPDATE, iap2.LANE_GUIDANCE)
COMPONENT = [(0, b"PN"), (1, b"PlayNav\0"), (2, b"\x01\x00"), (3, b"\x01\x00"), (4, b"\x01\x00"), (5, b"\x01\x00"),
             (6, b"\x00\x06"), (7, b"\x01\x00"), (8, b"\x00\x06")]


def identification(sent=b"\xae\x00\x68\x00", received=b"\xae\x01\x68\x01", extra=()):
    return iap2.control_message(iap2.IDENTIFICATION, [(0, b"Head Unit\0"), (6, sent), (7, received), (10, b"\x00"),
                                                      *extra])


def substitute(packet):
    """What the driver gets instead of a route guidance packet: an empty PowerUpdate under the same header."""
    return iap2.link_packet(iap2.control_message(0xAE01), packet[5], packet[6], packet[4], packet[7])


def on_control_session(packet):
    packet = packet[:7] + bytes([CONTROL_SESSION])
    return packet + bytes([iap2.checksum(packet)])


def packets_of(stream):
    """The link packets of a stream, moved to the control session of these tests."""
    packets, at = [], 0
    while at < len(stream):
        size = int.from_bytes(stream[at + 2:at + 4], "big")
        packets.append(on_control_session(stream[at:at + 8]) + stream[at + 9:at + size])
        at += size
    return packets


class Hook(unittest.TestCase):
    """pn_hook.c with a driver on one side and a phone on the other."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="playnav-hook-")
        self.stream_path = os.path.join(self.dir, "state", "stream")       # the hook makes the folder itself
        self.phone, transport = socket.socketpair()
        self.phone.settimeout(3)
        environment = dict(os.environ, PNHOOK_STREAM=self.stream_path, PNHOOK_LOG=os.path.join(self.dir, "hook.log"),
                           PNHOOK_RETRY_S="1")
        self.driver = subprocess.Popen([BIN["hook"], str(transport.fileno())], pass_fds=[transport.fileno()],
                                       env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        transport.close()
        self.piece = 0                                                      # the driver's write() size; 0 = whole

    def tearDown(self):
        self.driver.stdin.close()
        self.driver.stdout.close()
        self.driver.kill()
        self.driver.wait()
        self.phone.close()
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_restart_request_ends_the_process(self):
        # "Restart CarPlay": a fresh request (the time of the press) next to the stream ends mm-ipod with SIGTERM at
        # its next read() or write(); an old one is only removed
        os.makedirs(os.path.dirname(self.stream_path), exist_ok=True)
        request = os.path.join(os.path.dirname(self.stream_path), "restart-carplay")
        with open(request, "w") as f:
            f.write("%d\n" % (time.time() - 100))
        self.command("w " + bytes([0xFF, 0x55, 0x02, 0x00, 0xEE, 0x10]).hex())
        self.assertFalse(os.path.exists(request))
        self.assertIsNone(self.driver.poll())
        with open(request, "w") as f:
            f.write("%d\n" % time.time())
        time.sleep(1.1)                                     # looked for at most once a second
        self.driver.stdin.write(b"w ff\n")
        self.driver.stdin.flush()
        self.assertEqual(self.driver.wait(5), -signal.SIGTERM)
        self.assertFalse(os.path.exists(request))
        with open(os.path.join(self.dir, "hook.log")) as f:
            log = f.read()
        self.assertRegex(log, r"restart request 10[01] s old, dropped")
        self.assertIn("restart requested", log)

    def command(self, line):
        self.driver.stdin.write(line.encode() + b"\n")
        self.driver.stdin.flush()
        return self.driver.stdout.readline().decode().split(" ", 1)[1].strip()

    def write(self, data):
        size = self.piece or len(data)
        for at in range(0, len(data), size):
            piece = data[at:at + size]
            self.assertEqual(self.command("w " + piece.hex()), str(len(piece)))

    def read(self, size=4096):
        return bytes.fromhex(self.command("r %d" % size))

    def read_exactly(self, count, size=4096):
        data = b""
        while len(data) < count:
            data += self.read(min(size, count - len(data)))
        return data

    def wire(self, count):
        data = b""
        while len(data) < count:
            piece = self.phone.recv(count - len(data))
            self.assertTrue(piece, "the transport closed")
            data += piece
        return data

    def wire_packet(self):
        header = self.wire(9)
        self.assertEqual(sum(header) & 0xFF, 0, header.hex())
        packet = header + self.wire(int.from_bytes(header[2:4], "big") - 9)
        if len(packet) > 9:
            self.assertEqual(sum(packet[9:]) & 0xFF, 0, packet.hex())
        return packet

    def wire_is_quiet(self):
        self.phone.settimeout(0.2)
        try:
            return self.phone.recv(4096)
        except socket.timeout:
            return b""
        finally:
            self.phone.settimeout(3)

    def to_driver(self, data, expected=None):
        """The phone sends; the driver must read `expected` (the same bytes when not given)."""
        self.phone.sendall(data)
        expected = data if expected is None else expected
        self.assertEqual(self.read_exactly(len(expected)).hex(), expected.hex())

    def stream(self):
        try:
            with open(self.stream_path, "rb") as source:
                return source.read()
        except FileNotFoundError:
            return b""

    def synchronise(self):
        """Detect sequence and link synchronisation; the driver's sequence is 0x20 afterwards, the phone's 0x70."""
        self.write(DETECT)
        self.assertEqual(self.wire(6), DETECT)
        self.to_driver(DETECT)
        syn = iap2.link_packet(SYN_PAYLOAD, 0x20, 0, 0x80, 0)
        self.write(syn)
        self.assertEqual(self.wire_packet(), syn)
        self.to_driver(iap2.link_packet(SYN_PAYLOAD, 0x70, 0x20, 0xC0, 0))
        acknowledge = iap2.link_packet(b"", 0x20, 0x70, 0x40, 0)
        self.write(acknowledge)
        self.assertEqual(self.wire_packet(), acknowledge)

    def identify(self, message=None):
        """The driver identifies (sequence 0x21); returns the parameters the phone got."""
        self.write(iap2.link_packet(message or identification(), 0x21, 0x70, 0x40, CONTROL_SESSION))
        packet = self.wire_packet()
        self.assertEqual(packet[4:8], bytes([0x40, 0x21, 0x70, CONTROL_SESSION]))
        number, parameters = iap2.parse_control(packet[9:-1])
        self.assertEqual(number, iap2.IDENTIFICATION)
        return parameters

    def accept(self):
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.IDENTIFICATION_ACCEPTED), 0x71, 0x21, 0x40,
                                        CONTROL_SESSION))
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.AUTHENTICATION_SUCCEEDED), 0x72, 0x21, 0x40,
                                        CONTROL_SESSION))

    def handshake(self):
        self.synchronise()
        self.identify()
        self.accept()
        self.write(iap2.link_packet(b"", 0x21, 0x72, 0x40, CONTROL_SESSION))
        self.wire_packet()                                                  # StartRouteGuidanceUpdates
        self.wire_packet()                                                  # the driver's acknowledgement

    def test_identification_gains_route_guidance(self):
        self.synchronise()
        parameters = self.identify()
        self.assertEqual(parameters[:4], [(0, b"Head Unit\0"), (6, b"\xae\x00\x68\x00\x52\x00\x52\x03"),
                                          (7, b"\xae\x01\x68\x01\x52\x01\x52\x02\x52\x04"), (10, b"\x00")])
        self.assertEqual([number for number, _ in parameters[4:]], [30])
        self.assertEqual(iap2.parse_parameters(parameters[4][1]), COMPONENT)

    def test_start_is_sent_once_after_acceptance_and_authentication(self):
        self.synchronise()
        self.identify()
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.IDENTIFICATION_ACCEPTED), 0x71, 0x21, 0x40,
                                        CONTROL_SESSION))
        acknowledge = iap2.link_packet(b"", 0x21, 0x71, 0x40, CONTROL_SESSION)
        self.write(acknowledge)                                             # accepted, not authenticated: not yet
        self.assertEqual(self.wire_packet(), acknowledge)
        self.assertEqual(self.wire_is_quiet(), b"")
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.AUTHENTICATION_SUCCEEDED), 0x72, 0x21, 0x40,
                                        CONTROL_SESSION))
        self.write(iap2.link_packet(b"", 0x21, 0x72, 0x40, CONTROL_SESSION))
        start = self.wire_packet()
        self.assertEqual(start[4:8], bytes([0x40, 0x22, 0x72, CONTROL_SESSION]))    # the next sequence number
        self.assertEqual(iap2.parse_control(start[9:-1]),
                         (iap2.START_ROUTE_GUIDANCE, [(0, b"PN"), (1, b""), (2, b""), (3, b"")]))
        # the driver's packets are one higher from here on, and the phone's acknowledgements one lower for the driver
        self.assertEqual(self.wire_packet(), iap2.link_packet(b"", 0x22, 0x72, 0x40, CONTROL_SESSION))
        self.to_driver(iap2.link_packet(b"", 0x72, 0x22, 0x40, CONTROL_SESSION),
                       iap2.link_packet(b"", 0x72, 0x21, 0x40, CONTROL_SESSION))
        power = iap2.control_message(0xAE00, [(0, b"\x01")])
        self.write(iap2.link_packet(power, 0x22, 0x72, 0x40, CONTROL_SESSION))
        self.assertEqual(self.wire_packet(), iap2.link_packet(power, 0x23, 0x72, 0x40, CONTROL_SESSION))
        self.to_driver(iap2.link_packet(b"", 0x72, 0x23, 0x40, CONTROL_SESSION),
                       iap2.link_packet(b"", 0x72, 0x22, 0x40, CONTROL_SESSION))
        # a packet from before ours, sent again, keeps its number; an old acknowledgement stays as it is
        self.identify()
        self.to_driver(iap2.link_packet(b"", 0x72, 0x21, 0x40, CONTROL_SESSION))
        self.assertEqual(self.wire_is_quiet(), b"")                         # and no second start
        # many packets later (the 8-bit numbers wrapped) it is still one apart
        for sequence in range(0x23, 0x23 + 300):
            self.write(iap2.link_packet(power, sequence, 0x72, 0x40, CONTROL_SESSION))
            self.assertEqual(self.wire_packet()[5], (sequence + 1) & 0xFF)
            self.to_driver(iap2.link_packet(b"", 0x72, sequence + 1, 0x40, CONTROL_SESSION),
                           iap2.link_packet(b"", 0x72, sequence, 0x40, CONTROL_SESSION))

    def test_start_goes_again_until_the_phone_acknowledges_it(self):
        self.synchronise()
        self.identify()
        self.accept()
        self.write(iap2.link_packet(b"", 0x21, 0x72, 0x40, CONTROL_SESSION))
        start = self.wire_packet()
        self.assertEqual(start[4:8], bytes([0x40, 0x22, 0x72, CONTROL_SESSION]))
        self.wire_packet()                                                  # the driver's acknowledgement
        power = iap2.control_message(0xAE00, [(0, b"\x01")])
        self.write(iap2.link_packet(power, 0x22, 0x72, 0x40, CONTROL_SESSION))     # too soon: no repeat
        self.assertEqual(self.wire_packet(), iap2.link_packet(power, 0x23, 0x72, 0x40, CONTROL_SESSION))
        for tries in (2, 3):                                                # lost: the same packet, twice more
            time.sleep(2.1)
            self.write(iap2.link_packet(power, 0x22 + tries - 1, 0x72, 0x40, CONTROL_SESSION))
            self.assertEqual(self.wire_packet(), start)
            self.wire_packet()
        time.sleep(2.1)
        self.write(iap2.link_packet(power, 0x25, 0x72, 0x40, CONTROL_SESSION))     # three times is all
        self.assertEqual(self.wire_packet()[5], 0x26)
        self.assertEqual(self.wire_is_quiet(), b"")

    def test_an_acknowledged_start_does_not_go_again(self):
        self.handshake()
        self.to_driver(iap2.link_packet(b"", 0x72, 0x22, 0x40, CONTROL_SESSION),
                       iap2.link_packet(b"", 0x72, 0x21, 0x40, CONTROL_SESSION))
        time.sleep(2.1)
        power = iap2.control_message(0xAE00, [(0, b"\x01")])
        self.write(iap2.link_packet(power, 0x22, 0x72, 0x40, CONTROL_SESSION))
        self.assertEqual(self.wire_packet(), iap2.link_packet(power, 0x23, 0x72, 0x40, CONTROL_SESSION))
        self.assertEqual(self.wire_is_quiet(), b"")

    def test_driver_writing_in_pieces_changes_nothing_on_the_wire(self):
        for piece in (2, 5, 13):
            with self.subTest(piece=piece):
                self.tearDown()
                self.setUp()
                self.piece = piece
                self.synchronise()
                self.assertEqual(self.identify()[-1][0], 30)
                self.accept()
                power = iap2.control_message(0xAE00, [(0, b"\x01")])
                self.write(iap2.link_packet(power, 0x22, 0x72, 0x40, CONTROL_SESSION))
                self.assertEqual(self.wire_packet()[9 + 4:9 + 6], b"\x52\x00")     # our packet first, whole
                self.assertEqual(self.wire_packet(), iap2.link_packet(power, 0x23, 0x72, 0x40, CONTROL_SESSION))
                long = iap2.link_packet(os.urandom(6000), 0x23, 0x72, 0x40, OTHER_SESSION)     # longer than is kept
                self.write(long)
                self.assertEqual(self.wire_packet(), iap2.link_packet(long[9:-1], 0x24, 0x72, 0x40, OTHER_SESSION))

    def test_rejected_identification_switches_the_hook_off(self):
        self.synchronise()
        self.identify()
        self.to_driver(iap2.link_packet(iap2.control_message(0x1D03), 0x71, 0x21, 0x40, CONTROL_SESSION))
        again = iap2.link_packet(identification(), 0x22, 0x71, 0x40, CONTROL_SESSION)
        self.write(again)
        self.assertEqual(self.wire_packet(), again)                         # as the driver wrote it
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.IDENTIFICATION_ACCEPTED), 0x72, 0x22, 0x40,
                                        CONTROL_SESSION))
        self.to_driver(iap2.link_packet(iap2.control_message(iap2.AUTHENTICATION_SUCCEEDED), 0x73, 0x22, 0x40,
                                        CONTROL_SESSION))
        acknowledge = iap2.link_packet(b"", 0x22, 0x73, 0x40, CONTROL_SESSION)
        self.write(acknowledge)
        self.assertEqual(self.wire_packet(), acknowledge)
        self.assertEqual(self.wire_is_quiet(), b"")

    def test_identification_it_does_not_understand_is_left_alone(self):
        self.synchronise()
        for sequence, message in enumerate([
                iap2.control_message(iap2.IDENTIFICATION, [(0, b"Head Unit\0"), (6, b"\xae\x00")]),      # no list 7
                identification(extra=[(30, b"")]),                          # a guidance display of the driver's own
                identification(sent=b"\x52\x00\x52\x03")], 0x21):           # asks for guidance itself
            packet = iap2.link_packet(message, sequence, 0x70, 0x40, CONTROL_SESSION)
            self.write(packet)
            self.assertEqual(self.wire_packet(), packet)

    def test_driver_gets_everything_but_guidance_for_any_split(self):
        """The phone's bytes in pieces of any size into driver buffers of any size."""
        guidance = packets_of(iap2.demo_stream())[:12]
        music = iap2.link_packet(iap2.now_playing_message("Autobahn", "Kraftwerk", 0, 4, iap2.PLAYING), 0x90, 0x21,
                                 0x40, CONTROL_SESSION)
        others = [iap2.link_packet(iap2.control_message(0xAE01, [(0, b"\x00\x64")]), 0x91, 0x21, 0x40, CONTROL_SESSION),
                  iap2.link_packet(b"", 0x91, 0x21, 0x40, CONTROL_SESSION),
                  iap2.link_packet(bytes(range(256)) * 20, 0x92, 0x21, 0x40, OTHER_SESSION),      # longer than is kept
                  iap2.link_packet(iap2.control_message(iap2.ROUTE_GUIDANCE_UPDATE)[:-1] + b"\xff", 0x93)[:-1] + b"\x00",
                  b"\xff\x5a\x00\x01noise\xff", music]
        sent, expected, kept = b"", b"", b""
        for index, packet in enumerate(guidance):
            sent += packet + others[index % len(others)]
            expected += substitute(packet) + others[index % len(others)]
            kept += packet + (music if others[index % len(others)] is music else b"")
        for chunk, size, pause in ((1, 7, 0), (5, 4096, 0), (64, 3, 0.001), (300, 16, 0.001), (4096, 9, 0),
                                   (70000, 70000, 0)):
            with self.subTest(chunk=chunk, size=size):
                self.tearDown()
                self.setUp()
                self.synchronise()
                kept_before = self.stream()

                def phone():
                    for at in range(0, len(sent), chunk):
                        self.phone.sendall(sent[at:at + chunk])
                        time.sleep(pause)
                    self.phone.shutdown(socket.SHUT_WR)

                sender = threading.Thread(target=phone)
                sender.start()
                got = b""
                while True:
                    piece = self.read(size)
                    if not piece:
                        break
                    got += piece
                sender.join()
                self.assertEqual(got.hex(), expected.hex())
                self.assertEqual(self.stream()[len(kept_before):].hex(), kept.hex())

    def test_stream_file_gives_the_daemon_the_route(self):
        self.handshake()
        route = b"".join(packets_of(iap2.demo_stream(list(nav.DEMO_ROUTE)[:3])))
        for packet in packets_of(route):
            self.to_driver(packet, substitute(packet))
        stream = self.stream()
        self.assertEqual(stream, iap2.link_packet(SYN_PAYLOAD, 0x70, 0x20, 0xC0, 0) + route)
        self.assertEqual(core("decode", len(stream), stdin=stream).splitlines(), python_hints(route, len(route)))
        self.assertNotEqual(python_hints(route, len(route)), ["-"])
        # the phone starts the link over: the daemon forgets the route
        self.to_driver(iap2.link_packet(SYN_PAYLOAD, 0x10, 0x30, 0xC0, 0))
        stream = self.stream()
        self.assertEqual(core("decode", len(stream), stdin=stream).strip(), "-")
        with open(os.path.join(self.dir, "hook.log")) as log:
            text = log.read()
        self.assertIn("StartRouteGuidanceUpdates sent", text)
        self.assertIn("the first route guidance packet", text)


if __name__ == "__main__":
    unittest.main()
