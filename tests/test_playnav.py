"""PlayNav tests on the host (no car, no phone, no QNX toolchain):

  * the C iAP2 decoder (src/pn_iap2.c) gives the same hints as sdk/nbte/iap2.py, for any split of the stream
  * the C message builder (src/pn_nav.c) gives the same HUDTerminal messages as sdk/nbte/nav.py
  * src/pn_arrows.h is what nbte.nav generates now
  * the screen text fits the screen
  * the daemon end to end: stream file -> the hudsend arguments (a sink file instead of the displays) -> screen.txt

Run: python3 tools/test.py PlayNav
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))

from nbte import hudterm, iap2, kilist, nav                                         # noqa: E402

CFLAGS = ["-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Wall", "-Wextra", "-Werror",
          "-I", os.path.join(APP, "vendor", "nbte", "c"), "-I", os.path.join(APP, "src")]
CORE = ["src/pn_iap2.c", "src/pn_nav.c", "src/pn_list.c"]
ARROW_TEXT = {"straight": "straight", "slight_right": "slight right", "right": "right", "slight_left": "slight left",
              "left": "left", "uturn": "U-turn"}
ARROW_INDEX = {name: index for index, name in enumerate(nav.ARROWS)}
SCREEN_COLUMNS = 33
BIN = {}


def setUpModule():
    BIN["dir"] = tempfile.mkdtemp(prefix="playnav-test-")
    for name, sources in {"core": ["tests/core_host.c"] + CORE, "daemon": ["src/playnav.c"] + CORE}.items():
        BIN[name] = os.path.join(BIN["dir"], name)
        subprocess.run(["cc", *CFLAGS, *[os.path.join(APP, source) for source in sources], "-o", BIN[name]],
                       check=True)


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
    return "%s %s %s|" % (ARROW_TEXT[hint[0]], hint[1], hint[2])


def python_hints(stream, chunk):
    """The hint after every `chunk` bytes, the way core_host decode prints it."""
    session, lines, hint = iap2.Session(), [], None
    for at in range(0, len(stream), chunk):
        for hint in session.feed(stream[at:at + chunk]):
            pass
        lines.append(hint_line(session.guidance.hint()))
    return lines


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
        cases = [(type_, None) for type_ in (0, 1, 2, 4, 18, 20, 21, 26, 47, 48, 49, 50, 51, 99)]
        cases += [(0, angle) for angle in (-180, -165, -90, -65, -64, -20, -19, 0, 19, 20, 64, 65, 164, 165, 180)]
        for sequence, (type_, angle) in enumerate(cases):
            maneuver = [(1, bytes([0, 5])), (3, bytes([type_]))]
            if angle is not None:
                maneuver.append((11, (angle & 0xFFFF).to_bytes(2, "big")))
            route = [(11, b"90\0"), (12, bytes([2])), (13, bytes([0, 5]))]
            stream = (iap2.link_packet(iap2.control_message(0x5202, maneuver), sequence)
                      + iap2.link_packet(iap2.control_message(0x5201, route), sequence + 1))
            expected = ARROW_TEXT[iap2.arrow_of(type_, angle)]
            self.assertEqual(core("decode", len(stream), stdin=stream).strip(), "%s 90 m|" % expected, (type_, angle))


class Messages(unittest.TestCase):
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

    def test_distance_update_is_the_two_texts_of_show(self):
        for target in nav.TARGETS:
            whole = core("show", target, 2, "80", "m").split()
            texts = core("show", target, 2, "80", "m", "text").split()
            self.assertEqual(texts, [word for word in whole if word.split(":")[1] == "210"], target)
            self.assertTrue(texts)

    def test_unknown_target(self):
        self.assertEqual(subprocess.run([BIN["core"], "hide", "roof"], stdout=subprocess.PIPE).returncode, 1)

    def test_tables_are_generated_from_nbte_nav(self):
        with open(os.path.join(APP, "src", "pn_arrows.h")) as source:
            self.assertEqual(source.read().strip(), nav.c_header().strip(),
                             "regenerate: PYTHONPATH=vendor python3 -m nbte.nav c-header > src/pn_arrows.h")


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


class Screen(unittest.TestCase):
    def test_every_state_fits_the_screen(self):
        states = [(0, "both", -1, 0, 0, 0, "", 0, "", -1, 0),
                  (1, "cluster", 3, 0, 0, 0, "", 1, "", -1, 0),
                  (1, "both", 0, 99999, 99999, 99999, "Display answered (distance)", 1, "x" * 90, 998, 999,
                   3, "12.5", "km", "Rue du Faubourg Saint-Honore, Paris", 1),
                  (1, "both", 0, 1, 1, 0, "", 1, "\u0429\u0435\u0434\u0440\u0438\u043a " * 9, -1, 0),
                  (1, "6wa", 86400, 14, 3, 250, "hudsend did not run", 1, "\U0001F3B5" * 40, 2, 12,
                   5, "1000", "yd", "", 0)]
        for state in states:
            lines = core("screen", *state).split("\n")
            self.assertEqual(len(lines), 8, state)                          # seven lines and the final newline
            for line in lines:
                self.assertLessEqual(len(line), SCREEN_COLUMNS, line)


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
        hud = os.path.join(self.state, "hud")
        self.assertTrue(os.path.exists(hud), "no HUD claim while the hint is shown")   # apps/hudtach gives way
        self.wait(lambda: "Next: %s, %s %s" % (ARROW_TEXT[first[0]], first[1], first[2]) in self.screen()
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


if __name__ == "__main__":
    unittest.main()
