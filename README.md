# PlayNav — CarPlay turn-by-turn arrows on the cluster and head-up display ("CarPlay Hints")

Status: **in development. Does not work on a car.** In the emulator, on a synthetic stream, everything *after* the
decoded maneuver works: parsing, the hints on the cluster and the HUD, priority over the tachometer. One thing is
missing — the data source.

Українською: [README.uk.md](README.uk.md).

## What's missing (T12.4, not done)

The stock head unit does not ask the iPhone for route data, so the phone does not send it. For it to be sent, a
**hook** is needed — a library in the head unit's iAP2 process (`mm-ipod`) that declares a route display to the
phone on the fly and inserts a request for updates. Without it `stream` is always empty and PlayNav has nothing to
show.

This hook is **not implemented** in this repository yet, so there is no data source and PlayNav stays in
development.

A public third-party solution that does this step exists: `st1ng/nbtevo-carplay-advanced` (`src/rghook.c`,
PolyForm Noncommercial). If the owner brings up such a stream, PlayNav can consume it: the daemon
reads `/dev/shmem/playnav/stream`, the format is in `pn_iap2.c` / `docs/carplay-nav.md`.
We are also working on a similar solution.

The installer shows PlayNav with the status "in development" and **does not offer to install it** (`nbtapp.ini`
`development=yes`).

The iAP2 message numbers are also taken from third-party descriptions and are not verified against a recording of
a real session (T12.1). Details and sources — `docs/carplay-nav.md`.

## How it works

```
iPhone --iAP2 route guidance--> head unit's iAP2 process --(hook, not done yet)--> /dev/shmem/playnav/stream
   --> playnav-qnx: parse (pn_iap2.c) --> hint (arrow, distance, unit)
   --> hudsend (apps/hudsend): HUDTerminal messages (pn_nav.c) --> the 6WB cluster / HUD draw it themselves
```

- `playnav-qnx` — a daemon. The plugin starts it as the HMI loads, so hints work without the screen open. It reads
  the `stream` file (phone-to-head bytes, appended), and runs `hudsend` on each new hint. If the arrow is the same,
  it sends only the distance texts. It hides the hint when there is no route, when the phone is silent for `stale_s`
  seconds, when hints are off, and on stop.
- `libPlayNav.so` (file `PlayNav`) — the screen in the Media/Radio menu: status, the current hint, the track,
  counters, and the "Hints on / off" and "Media list on / off" buttons.
- Media list (0.2.0, off by default): the daemon reads NowPlayingUpdate from the same stream and keeps the cluster
  list (KIList, FBlock 0xCA) in step with the track: it shows neighbouring tracks once they have played, otherwise
  "title / n/N artist". Details and open questions — `docs/media-list-carplay-cluster.md`.
- A hint is never guessed: without a maneuver type or distance text from the phone, nothing is shown.
- Nothing is written to the car except the HUDTerminal messages to the cluster/HUD (the same ones the stock
  navigation sends).

`playnav.conf` next to the plugin (optional): `target=both|cluster|hud|6wa`, `stale_s=60` (0 = never),
`media=on|off` (media list on at start; off by default), `sink=FILE` (tests: append the hudsend arguments to a
file instead of running it).
State in `/dev/shmem/playnav/` (RAM): `stream`, `screen.txt`, `playnav.log`, `playnav.pid`, the `off` (hints off)
and `media` (media list on) switches; `hud` exists while a hint is on the HUD (0.2.1: the `apps/hudtach` tachometer
gives way then; the `cluster` target does not set it).

## Build and check

```bash
apps/playnav/build.sh                  # daemon + plugin + hudsend -> packages/PlayNav
python3 tools/test.py PlayNav          # host tests: C parse and C messages against nbte.iap2 / nbte.nav, daemon end-to-end
python3 tools/dev.py PlayNav           # build + hot-deploy into the emulator + screen review + tests
python3 tools/carplay_drive.py --app   # a phone-less drive: stream -> check on the cluster side (kombi-sim)
```

The arrow and display-profile tables (`src/pn_arrows.h`) are generated from `sdk/nbte/nav.py`:
`cd framework && python3 -m nbte.nav c-header > ../apps/playnav/src/pn_arrows.h` (a test verifies this).

## Open questions

- The hook for the iAP2 stream on the head unit (T12.4): not done (see "What's missing" above).
- When the stock BMW navigation is guiding, it must win; how to detect that is not yet worked out.
- `stale_s=60` and the "route guidance" threshold (5 s) are guesses, to be tuned on a car.
- The distance text is ASCII only (the phone's digits); other characters become `?`.

## On a car: the first step (read only)

On a car CarPlay sits separately from the firmware (the 007_030 emulator image does not have it), so the hook is
written for whatever is found on the unit. First a single read-only pass, 5-10 minutes:

```bash
asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py             # ignition on, phone not connected
asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py --session   # CarPlay on screen, a route in Apple Maps
```

It mounts and writes nothing: listing commands plus copies of the iAP2 process binaries and its libraries into
`work/car/carplay-*/` (the report is `report.txt`). From this one can see which process talks to the phone, where
it is started from, and whether a wrapper can be placed in front of it without writing to flash (a path-manager
link in RAM, gone after a reboot).
