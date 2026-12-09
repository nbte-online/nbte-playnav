#!/usr/bin/env python3
"""car_probe.py - read-only look at the car's CarPlay stack, the first step to PlayNav on the car (T12.1).

    asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py               idle: what is installed, how it starts
    asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py --session     during a CarPlay session with a route
                                                                              in Apple Maps: the live processes too
    options: --host 169.254.199.119 --user root --password ... --no-fetch

Reads only: no remount, no write, no process is touched. Over the asset tool's SSH session (HeadUnit) it runs
listing commands and copies the binaries of the iAP2 / CarPlay processes and their own libraries to the laptop
(work/car/carplay-<time>/, never committed), for reading off the car. Every command and its output is kept in
report.txt next to them.

What it answers: which process speaks iAP2 to the phone (mm-ipod or another), its path, arguments and
environment, which libraries it loads (the libc read()/write() a preloaded library would interpose), who starts
it and with which config, and whether the binary's folder is a read-only mount (a path-manager link would then
be the only way to put a wrapper in front of it).
"""
import argparse
import os
import re
import shlex
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "asset-tool"))

import nbtevo_assets as engine                                                       # noqa: E402

NAMES = re.compile(r"ipod|iap|carplay|airplay|mm-|conn|mfi|nbtcarplay|cplay", re.I)
BINARY = re.compile(r"/(?:mm-ipod|[^/.]*(?:carplay|iap2|ipod)[^/.]*|[^/]*(?:carplay|iap2|ipod)[^/]*\.so[.\d]*)$", re.I)
SEARCH_DIRS = ["/opt", "/usr", "/proc/boot", "/etc", "/var/opt", "/fs/sda0/opt", "/net/hu-omap/fs/sda0/opt"]
OUTPUT_LINES = 600
FETCH_LIMIT = 40 * 1024 * 1024                         # bytes in all
SYSTEM_LIBS = ("/proc/boot/", "/lib/", "/usr/lib/libc", "/usr/lib/ldqnx")

IDLE_COMMANDS = [
    "uname -a",
    "cat /etc/version 2>/dev/null; cat /opt/sys/etc/version* 2>/dev/null",
    "mount",
    "df -k 2>/dev/null",
    "ls -l /opt/conn /opt/conn/bin /opt/conn/bin/carplay /opt/conn/lib /opt/conn/etc 2>&1",
    "ls -l /bin/ln /proc/boot/ln /usr/bin/ln 2>&1",
    "pidin arg 2>&1",
]


def search_command():
    dirs = " ".join(SEARCH_DIRS)
    return ("for d in %s; do [ -d $d ] && find $d -xdev \\( -iname '*ipod*' -o -iname '*iap*' -o -iname '*carplay*'"
            " -o -iname '*airplay*' \\) 2>/dev/null; done" % dirs)


def config_command():
    return ("for d in /etc /opt/conn/etc /opt/sys/etc /opt/mm/etc /var/opt; do [ -d $d ] && "
            "grep -ril -e mm-ipod -e carplay -e iap2 $d 2>/dev/null; done")


class Probe:
    def __init__(self, hu, out_dir):
        self.hu = hu
        self.out_dir = out_dir
        self.report = open(os.path.join(out_dir, "report.txt"), "w")

    def run(self, command):
        rc, so, se = self.hu.run(command)               # no head(1) on the unit: cut here
        lines = so.splitlines(True)
        if len(lines) > OUTPUT_LINES:
            so = "".join(lines[:OUTPUT_LINES]) + "... %d more lines\n" % (len(lines) - OUTPUT_LINES)
        self.report.write("$ %s\n%s%s[rc %d]\n\n" % (command, so, se, rc))
        self.report.flush()
        print("$ %s  (%d lines)" % (command[:100], so.count("\n")))
        return so

    def fetch(self, remote, budget):
        local = os.path.join(self.out_dir, "files", remote.lstrip("/"))
        if os.path.exists(local):
            return budget
        rc, so, _ = self.hu.run("ls -l %s" % shlex.quote(remote))
        parts = so.split()
        size = int(parts[4]) if rc == 0 and len(parts) > 4 and parts[4].isdigit() else 0
        if not size or size > budget:
            self.report.write("fetch %s: skipped (size %d, budget %d)\n" % (remote, size, budget))
            return budget
        data = self.hu.read_file(remote)
        os.makedirs(os.path.dirname(local), exist_ok=True)
        with open(local, "wb") as f:
            f.write(data)
        self.report.write("fetch %s: %d bytes, sha256 %s\n" % (remote, len(data), engine.sha256(data)))
        print("fetched %s (%s)" % (remote, engine.human(len(data))))
        return budget - len(data)


def processes(pidin_arg):
    """[(pid, argument line)] of the processes whose arguments look like the iAP2 / CarPlay stack."""
    found = []
    for line in pidin_arg.splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2 and parts[0].isdigit() and NAMES.search(parts[1]):
            found.append((parts[0], parts[1].strip()))
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default=None)
    ap.add_argument("--port", type=int, default=22)
    ap.add_argument("--user", default="root")
    ap.add_argument("--password", default="ts&SK412")
    ap.add_argument("--session", action="store_true", help="CarPlay is connected and a route is being guided")
    ap.add_argument("--no-fetch", action="store_true")
    a = ap.parse_args()

    out_dir = os.path.join(ROOT, "work", "car", "carplay-%s%s" % (time.strftime("%Y%m%d-%H%M%S"),
                                                                 "-session" if a.session else ""))
    os.makedirs(out_dir)
    hu = engine.HeadUnit(a.host, a.user, a.password, port=a.port)     # no host: DEFAULT_HOSTS in order
    try:
        hu.connect()
    except engine.Fail as e:
        sys.exit(str(e))
    probe = Probe(hu, out_dir)
    try:
        for command in IDLE_COMMANDS:
            probe.run(command)
        found_files = probe.run(search_command()).split()
        probe.run(config_command())
        live = processes(probe.run("pidin arg 2>&1"))
        binaries = set(f for f in found_files if "/hmi/" not in f and BINARY.search(f))
        for pid, args in live:
            probe.run("pidin -p %s mem 2>&1" % pid)
            probe.run("pidin -p %s env 2>&1" % pid)
            probe.run("pidin -p %s fds 2>&1" % pid)
            exe = args.split()[0]
            if exe.startswith("/"):
                binaries.add(exe)
            maps = hu.run("pidin -p %s mem 2>&1" % pid)[1]
            for lib in re.findall(r"(/\S+\.so[.\d]*)", maps):
                if not lib.startswith(SYSTEM_LIBS):
                    binaries.add(lib)
        if a.session and not live:
            print("no iAP2 / CarPlay process found: is the phone connected and CarPlay on screen?")
        if not a.no_fetch:
            budget = FETCH_LIMIT
            for remote in sorted(binaries):
                budget = probe.fetch(remote, budget)
    finally:
        probe.report.close()
        hu.close()                                       # nothing was remounted: plain disconnect
    print("\nreport: %s" % os.path.join(out_dir, "report.txt"))


if __name__ == "__main__":
    main()
