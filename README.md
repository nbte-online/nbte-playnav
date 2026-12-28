# PlayNav — CarPlay turn-by-turn arrows on the cluster and head-up display ("CarPlay Hints")

![The CarPlay Hints screen](screenshot.png)
![The sample arrow on the head-up display](hud-frame.png)
![Position on the HUD](position.png)

The whole chain: the hook in the iAP2 process, parsing, the hints on the cluster and the HUD with the displays found
by themselves, priority over the tachometer. Host tests play the driver and the phone; the emulator runs the rest on
a synthetic stream; what was seen on a real car is in "Status" below.

Українською: [README.uk.md](README.uk.md).

## Status (2026-12-21)

- Works on the car (2026-12-10, 0.5.2, 6WA cluster with HUD): CarPlay route hints on the cluster and the HUD.
- Known on the car (0.6.0): no hints after a cold start until CarPlay reconnected, no track name on a 6WB cluster.
  Changes for both are in later versions, not yet rechecked on the car.
- Not yet on the car: 0.8.2, where the arrow no longer covers the tachometer bar on a 6WA; 0.8.4: gives way to the
  BMW navigation by itself, skips the start-of-route marker after a reroute, the "Restart CarPlay" row; 0.8.5:
  street fallback, lanes kept until the turn; 0.8.6: Cyrillic as it is on the 6WB cluster and HUD (no longer
  spelled in Latin) and on the main-menu tile.

## The iAP2 hook

The stock head unit does not ask the iPhone for route data, so the phone does not send it. `libpnhook.so`
(`src/pn_hook.c`) is loaded into the head unit's iAP2 process (`mm-ipod`) with `LD_PRELOAD`, stands in front of
`read()` / `write()` and touches only the descriptor iAP2 runs on:

- it adds the route guidance messages (0x5200/0x5203 and 0x5201/0x5202/0x5204) and one
  `RouteGuidanceDisplayComponent` to the driver's `IdentificationInformation` (0x1D01);
- after `IdentificationAccepted` and `AuthenticationSucceeded` it sends one `StartRouteGuidanceUpdates` (0x5200) of
  its own. The packet takes the next sequence number, so the driver's later numbers go out one higher and the
  driver sees the phone's acknowledgements one lower. Until the phone acknowledges it, the packet goes again under
  the same number (at most twice, at least `PNHOOK_RETRY_S`, 2 s, apart): the driver cannot repeat a packet it does
  not know;
- it appends the phone's route guidance packets to `/dev/shmem/playnav/stream` and gives the driver an empty
  `PowerUpdate` (0xAE01) under the same header instead: the driver does not know these messages. Link
  synchronisation and `NowPlayingUpdate` are copied to the stream and passed on unchanged;
- if the phone rejects the changed identification (0x1D03), the hook changes nothing more until the process ends.

Since 0.5.3 the hook follows the Hints button (`hook=auto`, the default): hints on put it in, hints off take it
out; there is no separate button any more. `hook=off` in `playnav.conf` leaves it alone; by hand:
`playnav-qnx hook-on` (`hook-off`, `hook-status`). On a car (6WA, 2026-12-10, 0.5.2) the hook brought CarPlay route
hints onto the cluster and HUD. The daemon copies `mm-ipod` to `/dev/shmem/playnav/hook/`, puts
a wrapper script next to it (`LD_PRELOAD` + run the copy) and sets a path manager link (`ln -sP`) on
`/opt/conn/bin/carplay/mm-ipod`. All of it is in RAM: nothing is written to flash, and the link is gone after a
restart of the head unit. It applies from `mm-ipod`'s next start (the next CarPlay connection). If CarPlay does
not start with the hook, `playnav-qnx hook-off` or a restart of the head unit brings the stock state back.

"Restart CarPlay" (0.8.4, the main screen): the HMI may not signal `mm-ipod`, so the row writes the time of the press
to `/dev/shmem/playnav/restart-carplay`; the hook inside `mm-ipod` looks for it at most once a second, removes it and
ends `mm-ipod` (SIGTERM), and the head unit starts a new CarPlay session as after reconnecting the phone. A request
older than 15 s is only removed. Without the hook in `mm-ipod` (hints off, or the hook went in after CarPlay
started) nothing reads it: reconnect the phone then. Not yet tried on a car.

After a reroute the phone's list starts with a "start route" marker (iAP2 type 11) a few metres ahead. While it is at
most 30 m away PlayNav shows the maneuver after it, with that maneuver's own distance from the marker; without that
distance, or farther away, the marker itself (a straight arrow).

What may still differ on another car or firmware: whether the copy runs from `/dev/shmem` (for that case the wrapper
takes the binary from `/fs/sda0`), whether the driver writes its first packet with one `write()` (the hook
recognises the transport by the first two bytes), whether the 0xAE01 substitute suits this version of `mm-ipod`.

The protocol facts (which parameters, the 0xAE01 substitute, the order of the handshake) are findings of the public
project `st1ng/nbtevo-carplay-advanced` (PolyForm Noncommercial). The code of `pn_hook.c` is written anew, not
copied from that project; if PlayNav is ever distributed commercially, have a lawyer check this.

The installer shows PlayNav with the status "in development" and **does not offer to install it** (`nbtapp.ini`
`development=yes`).

The iAP2 message numbers are also taken from third-party descriptions and are not verified against a recording of
a real session (T12.1). Details and sources — `docs/carplay-nav.md`.

## How it works

```
iPhone --iAP2 route guidance--> head unit's iAP2 process + libpnhook.so (hook) --> /dev/shmem/playnav/stream
   --> playnav-qnx: parse (pn_iap2.c) --> hint (arrow, distance, unit)
   --> hudsend (sdk/native/hudsend): HUDTerminal messages (pn_nav.c) --> the 6WB cluster / HUD draw it themselves
```

- `playnav-qnx` — a daemon. The plugin starts it as the HMI loads, so hints work without the screen open. It reads
  the `stream` file (phone-to-head bytes, appended), and runs `hudsend` on each new hint. If the arrow is the same,
  it sends only the distance texts. Between two routes (no maneuver list, route state loading / locating /
  rerouting / no route) it keeps the last hint for `grace_s`; when the phone names the next maneuver before
  describing it, it keeps the old arrow for `wait_s` instead of giving it the new distance. It hides the hint at
  once at arrival, at a link resync, when the iAP2 process (`session_process`) ends, while the `yield` file exists
  (BMW navigation guides), when the phone sends no route guidance for `stale_s` seconds (media updates do not count:
  a dead route is not kept alive by the track), when hints are off, and on stop. At start it skips an old `stream` if
  the iAP2 process is not running (the session that wrote it is over); before emptying the file past 256 KB it reads
  it to the end once more under a file lock, so a packet appended meanwhile is not lost; on the head unit
  (`/dev/shmem` has no file locks) it never empties the file, the hook starts it over past 1 MB.
- Lanes: LaneGuidanceInformation (0x5204) sets are kept by index and the row the phone shows now is on the
  screen; a row the phone hides again before the turn stays until the current maneuver changes (0.8.5) (`.` not good,
  `o` good, `*` preferred). It also goes to the 6WB lane cells (handles 0x23/0x24) under the arrow, on the cluster and
  (target `both`/`hud`) on the HUD. Since 0.9.0 this is on by default, with the switch "Lanes" on the screen
  (`lanes=off` in the conf sets the first state):
  - the row is a road seen from the driver's seat: up to 8 lanes, solid edges, dashed lines between them. The lanes to
    take are filled orange with a white arrow; a good but not preferred lane has a white arrow on the road colour, the
    others a dim one. In a lane with several directions only the one to follow is white. The phone tells which lanes
    to take, not in which lane the car is now;
  - the arrows are drawings too (`arrows/lane_*.svg`), see "Build and check";
  - cluster: 283 x 40 cell, the road from y 4 (a slanted edge at y 0 loses its top rows). The new row goes
    into the hidden cell, that cell is shown, and only then the old one is hidden: no blink, no dimming;
  - HUD: one 184 x 17 cell drawn at y 74-88 (its coordinates go on below the picture). It is shown once and then
    only emptied and redrawn: switching a HUD lane cell on or off during the BMW navigation's speed-camera warning
    takes the warning away;
  - the turn picture's neighbours 0x21/0x22 (side masks) are never shown.
- `libPlayNav.so` (file `PlayNav`) — the screen in the Media/Radio menu: status, the current hint, the track,
  counters, and four buttons that carry their state: "Hints: on", "Track on cluster: off" (0.5.3),
  "Track on HUD: on" and "Lanes: on" (0.9.0). Before the first bytes from the phone it
  says "Phone: no data, hook off" when the hook is not on.
- Media list (0.2.0, off by default): the daemon reads NowPlayingUpdate from the same stream and keeps the cluster
  list (KIList, FBlock 0xCA) in step with the track: it shows neighbouring tracks once they have played, otherwise
  "title / n/N artist". The screen names what is missing: "no track, updates: N" (the phone sends no title) or
  "not sent (code)" (`hudsend` failed); `playnav.log` has the same. Details and open questions — `docs/media-list-carplay-cluster.md`.
- Track on the HUD (0.9.0, on by default, switch "Track on HUD"): when the song changes, its name stands on the 6WB
  HUD for 8 seconds, in the street line of the navigation area (handle 0x1A, about 24 characters): "title - artist",
  or, when both do not fit, the title for the first half and the artist for the second. Next to an arrow only that line
  changes; the BMW navigation always wins; the tachometer (HudTach) gives way for those seconds. Hints off hides it
  too. Seen in the emulator, not yet on a car.
  ![The track on the HUD, alone and next to an arrow (emulator)](hud-track.png)
- A hint is never guessed: without a maneuver type or distance text from the phone, nothing is shown.
- Nothing is written to the car except the HUDTerminal messages to the cluster/HUD (the same ones the stock
  navigation sends).
- Transmission type (0.5.0): `hudsend` sends with type 0, as every BMW 6WB so far takes; a cluster that refuses
  with code 41 "not available" (MINI F5x/F60) gets the same message again with type 4, and everything after it.
  PlayNav notes that at the probe (`playnav.log`: "the display takes transmission type 4 only") and passes `-x 4`
  from then on.

PlayNav stores the Hints and Media list choices in `/var/opt/playnav/off` and `/var/opt/playnav/media`
(1 or 0). The daemon restores the RAM flags at startup. These choices and the HUD layout survive HMI restarts,
reboots and plugin updates. On startup, PlayNav copies an existing plugin configuration if the saved file is missing.
Start the updated app once before replacing the plugin folder again.

With `street=on`, the 6WB cluster and HUD show the street after the maneuver above the distance (handle 0x1A,
checked on the 6WB firmware in the emulator, not yet in a car). The default is `street=off`. The 6WA's street field
is unknown, so the 6WA gets none. When the phone names no road for the maneuver, its description is shown, then
the current road (0.8.5). Texts go to the 6WB as UTF-16 (0.8.6): street, distance and unit show Cyrillic as it is
(`вул. Шевченка`, `км`), and so do Latin with marks, Greek and the other scripts the 6WB font draws. The Ukrainian
apostrophe U+02BC becomes `’`; a character the font has no glyph for (emoji, arrows) is left out, never shown as
`?`. The font's table is `WB_GLYPHS` in `sdk/nbte/nav.py`, read off the 6WB firmware in the emulator; `nbte font6wb
check` checks it again there. The 6WA has always got UTF-16. The main-menu tile shows the street in Cyrillic too
(0.8.6; before, it showed `?`).

![Cyrillic street on the 6WB cluster, emulator](cyrillic-cluster.png)

`/var/opt/playnav/playnav.conf` (optional): `target=auto|both|cluster|hud|6wa` (default `auto`, see below),
`detect_s=30`, `stale_s=60` (0 = never),
`grace_s=8`, `wait_s=3`, `lanes=off|on`, `song=on|off`, `song_s=8` (how long a new track stays on the HUD), `street=off|on`, `session_process=mm-ipod` (empty = do not watch; read from
`/proc/<pid>/exefile`), `media=on|off` (initial choice until changed on screen, default off), `hook=auto|off` (the
iAP2 hook;
auto = follows the Hints switch, the default; `on` is read as auto), `sink=FILE` (tests: append the hudsend arguments to a
file instead of running it; `target=auto` then still asks a fake `hudsend` next to the plugin, without one it
means `both`).
State in `/dev/shmem/playnav/` (RAM): `stream`, `screen.txt`, `playnav.log`, `hook.log` (the hook's log), `hook/`
(the wrapper and the copy of `mm-ipod`), `playnav.pid`, the `off` (hints off)
and `media` (media list on) mirrors, `yield` (exists = the BMW navigation guides: PlayNav stays out; 0.8.4: the PlayNav
screen plugin inside the HMI creates and removes it from the HMI's own copy of the navigation's RG_GuidanceActive
value, on the 2026 ID5 HMI build only: another build leaves it alone and says so in `playnav-app.log`); `hud` exists while a hint is on the HUD (0.2.1: the `apps/hudtach` tachometer
gives way then; the `cluster` and `6wa` targets do not set it; 0.6.0: it holds `share` while our own digits are off,
the tachometer keeps a thin rpm strip at the top of the 6WB HUD picture, and the arrow, roundabout and camera are drawn
smaller below it; before the first hint PlayNav waits up to 2 s for the tachometer's `/dev/shmem/hudtach/yielded`
instead of a fixed pause); `displays` holds the target `auto` found.

### Which displays: `target=auto`

hudsend sends only once every HUDTerminal instance it is given is on the bus, so `both` on a car without the HUD
instance (82.02) showed nothing, not even on the cluster. `auto` (the default) asks each instance on its own with
ImageGetSize (0xC04, read only) on the nav plane 0x1F:

| Answer | Taken as |
|---|---|
| instance 0, 6WB form `[00 1f 01]` answered | 6WB cluster |
| 6WB form refused, 6WA form `[00 05]` answered | 6WA cluster (then the HUD is not asked) |
| both forms refused | the cluster is there without its handles yet (the BMW navigation sets them up): 6WB, asked again in `detect_s` |
| instance 2 answered (or refused) | HUD |
| no answer (hudsend timeout, 6 s) | no such display |

The result is `both`, `cluster`, `hud` or `6wa`; the screen shows it in place of the target (`6WB+HUD`, `6WB`,
`HUD`, `6WA`, `searching`, `none`), `playnav.log` has every probe. It is kept in `displays` and used at the next
start without asking; a send the displays do not take, or no display found, makes PlayNav ask again after
`detect_s`. When only one of the two displays answered (the other may still be waking up) it asks twice more; a kept
`hud` is checked again too. Delete `displays` and restart PlayNav to look afresh. A named target is never probed.
In the emulator the 6WB answers 0x1F with 221 x 158 (as on a car, F10) and instance 2 with 120 x 72.
On some cars instance 2 is hosted by the 6WB itself, so an answer there does not prove HUD hardware: hints to a
missing HUD go nowhere and cost nothing.

Processor (0.9.1): with nothing to do the daemon looks around every 500 ms instead of its working pace. The owner can
change or switch this off in `/var/opt/nbte/power.conf` (`playnav.background=full`):
[background-load.md](https://github.com/nbte-online/nbte-sdk/blob/main/docs/background-load.md).

## The route on the Navigation card (0.7.0, changed in 0.9.0)

A pad for the Navigation card of the main menu (`LT_Table_ID6L_Not_Pad`), used by Deck's card variant "CarPlay",
which is a lab switch for now. It is not a choice of the ConnectedDrive card any more: `applicationType` in
`res/PlayNav.xml` is a category the HMI has no menu rule for, so no row is created. The pad shows the next
maneuver as a large white arrow (roundabout, speed camera, or a grey arrow with "No route") and one line
"150 m  Main St" under it, at most 20 characters, in Latin-1 (a letter the HMI font lacks becomes `?`). A touch
opens the PlayNav screen.

How: `playnav-qnx` writes `/dev/shmem/playnav/tile.txt` ("<picture>\n<text>\n", `pn_tile` in `src/pn_nav.c`)
whenever the hint changes; the plugin reads it every 2 s, also with its screen closed, and fills the pad. Pictures
and the pad's name are in `PlayNav_ALL_Images.zip` / `PlayNav_ALL_Texts.zip`, built by `res/make_db.py` from the
arrow polygons of `nbte.nav` (the cluster's own drawing). Emulator check: `apps/playnav/tools/tile_review.py bring`,
then `pictures`.

This is not the CarPlay map itself (T55): that needs the phone's video surface placed in the tile, see
`docs/roadmap.md` T55.

From 0.8.3 the same hint ("150 m  Main St", in UTF-8) is also the live line of PlayNav's row on App Installer's Home
(`pn_tile_info`, SDK `nbte_tileinfo.h`: `/dev/shmem/nbte/tile/PlayNav`, gone a minute after the last hint and when
the daemon stops).

## Waze

Waze on an iPhone tells CarPlay that it gives no route guidance, so its turns do not come over iAP2. While such an app
is the source, `playnav-qnx` starts a child process that looks at the head unit's picture twice a second and reads the
Waze banner: the arrow, the distance, the street, and the speed camera alert. Waze therefore has to be visible on the
CarPlay screen, full screen or in the CarPlay dashboard. The reader was built on frames of the real app; hints from
Waze on a car with a route are not verified yet.

Keys in `playnav.conf`: `waze=on` (default), `off`, or `always` (read the picture whatever the phone says);
`waze_poll_ms=500` (100 or more). For development: `waze_frame=FILE.ppm` reads a file instead of the screen,
`waze_record=DIR` keeps up to 300 frames whose reading changed. They show the map, so delete them afterwards.

## Maneuvers without an arrow are recorded for the admin (0.8.0)

When CarPlay sends a maneuver we have no arrow for (an off ramp, a ferry, an arrival side...), the cluster shows
the nearest arrow we have, and `playnav-qnx` writes one line to `/var/opt/playnav/maneuvers.log`: the type number
and its name, the angle, the other parameters (numbers as hex, texts only as their length: no street names),
what was drawn, the distance and the lanes. Each type is written once per run; the file stops at 32 KB.
With it, `playnav-qnx grab` saves the current CarPlay frame, shrunk 3 times, as `unknown-N.txt` (at most 4; a PPM
in base64, decode: `tail -n +2 FILE | base64 -d > f.ppm`).

This runs only when the admin tool Diag is installed next to PlayNav (its `nbtapp.ini`): Diag is installed by the
admin alone, and installing it is the owner's consent. Diag serves `/var/opt/playnav` to the admin page of that
car only; nothing is published. `record=off` in `playnav.conf` turns it off, `record_dir=` moves it.
We use the records to see which arrows are still missing.

## Build and check

```bash
apps/playnav/build.sh                  # daemon + hook + plugin + hudsend -> packages/PlayNav
python3 tools/test.py PlayNav          # host tests: C parse and C messages against nbte.iap2 / nbte.nav, daemon end-to-end
python3 tools/dev.py PlayNav           # build + hot-deploy into the emulator + screen review + tests
python3 tools/carplay_drive.py --app   # a phone-less drive: stream -> check on the cluster side (kombi-sim)
```

The arrows are drawings: `arrows/*.svg` (white is the way to go, grey the road not taken; a left arrow is the mirrored
right one) and `arrows/digit_*.svg` for the exit number. After a change run `python3 tools/make_arrows.py`: it writes the
dictionary `sdk/nbte/nav_arrows.py` and the C tables `src/pn_arrows.h` and `src/pn_arrow_ids.h`; the code only names an
arrow. A test checks that all of them match the drawings. `/usr/bin/python3 tools/make_arrows.py --sheet out.png` draws
every arrow on one picture (needs Pillow).

## Open questions

- The first run of the hook on a new car: `hook-on` by hand, then read `/dev/shmem/playnav/hook.log`.
- When the stock BMW navigation is guiding, it must win: since 0.8.4 the plugin reads the HMI's copy of the
  navigation's RG_GuidanceActive value (the one the cluster gets too) and creates `yield`. The emulator has no
  navigation, so only "object found, not guiding" is tested there; the first BMW route on a car must show
  `BMW guidance: on, hints give way` in `/dev/shmem/playnav-app.log` and the hint gone from the cluster.
- `stale_s=60`, `grace_s=8`, `wait_s=3` and the "route guidance" threshold (5 s) are guesses, to be tuned on a car.
- The route state and lane parameter numbers (route state 1, lane index 16, lanes showing 18; 0x5204: index 1,
  LaneInformation 2 with position 0, status 1, angles 2, highlight 3) are second-hand, like the rest.
- The lane cells on our car (size, HUD offset, no dimming with the new order) and whether `/proc/<pid>/exefile`
  names mm-ipod on the head unit: to check on a car. `lanes=on` is the default since 0.9.0; the row was
  seen on the HUD of the emulator only, whose cluster does not draw the lane cells.
- `target=auto` on a car: whether a car without a HUD answers on instance 2, and whether the cluster refuses
  ImageGetSize before the BMW navigation has set up its handles (then it is asked again every `detect_s`).

## On a car: the first step (read only)

On a car CarPlay sits separately from the firmware (the 007_030 emulator image does not have it), so the hook is
written from third-party descriptions of `mm-ipod`, not for a unit we have checked. First a single read-only pass, 5-10 minutes:

```bash
asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py             # ignition on, phone not connected
asset-tool/.venv/bin/python apps/playnav/tools/car_probe.py --session   # CarPlay on screen, a route in Apple Maps
```

It mounts and writes nothing: listing commands plus copies of the iAP2 process binaries and its libraries into
`work/car/carplay-*/` (the report is `report.txt`). From this one can see which process talks to the phone, where
it is started from, and whether a wrapper can be placed in front of it without writing to flash (a path-manager
link in RAM, gone after a reboot).

## Contact

Questions, ideas, bug reports: info@nbte.online. Install the apps on your car: [nbte.online](https://nbte.online).
