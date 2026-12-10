# PlayNav — CarPlay turn-by-turn arrows on the cluster and head-up display ("CarPlay Hints")

Status: **in development. Not verified on a car.** The whole chain is written (0.4.0): the hook in the iAP2
process, parsing, the hints on the cluster and the HUD with the displays found by themselves, priority over the
tachometer. The hook is checked by host tests (the test plays the driver and the phone) and loads on the emulated
head unit; the rest is checked in the emulator on a synthetic stream. It has not met a real `mm-ipod` or a real
iPhone yet.

Українською: [README.uk.md](README.uk.md).

## The iAP2 hook (T12.4): written, not verified on a car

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

Switching it on is the owner's separate decision, off by default: `hook=on` in `playnav.conf` or
`playnav-qnx hook-on` (`hook-off`, `hook-status`). The daemon copies `mm-ipod` to `/dev/shmem/playnav/hook/`, puts
a wrapper script next to it (`LD_PRELOAD` + run the copy) and sets a path manager link (`ln -sP`) on
`/opt/conn/bin/carplay/mm-ipod`. All of it is in RAM: nothing is written to flash, and the link is gone after a
restart of the head unit. It applies from `mm-ipod`'s next start (the next CarPlay connection). If CarPlay does
not start with the hook, `playnav-qnx hook-off` or a restart of the head unit brings the stock state back.

What is **not verified** and may fail on a car: whether the copy runs from `/dev/shmem` (for that case the wrapper
takes the binary from `/fs/sda0`), whether the driver writes its first packet with one `write()` (the hook
recognises the transport by the first two bytes), whether the 0xAE01 substitute suits this version of `mm-ipod`.

The protocol facts (which parameters, the 0xAE01 substitute, the order of the handshake) are findings of the public
project `st1ng/nbtevo-carplay-advanced` (PolyForm Noncommercial). The code of `pn_hook.c` is written anew, not
copied from that project; if PlayNav is ever distributed commercially, have a lawyer check this.

The installer shows PlayNav with the status "in development" and **does not offer to install it** (`nbtapp.ini`
`development=yes`) until the hook is verified on a car.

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
  screen (`.` not good, `o` good, `*` preferred). With `lanes=on` it also goes to the 6WB lane strip (handles
  0x23/0x24) as small arrows; off by default, because the strip's size is not confirmed on a car.
- `libPlayNav.so` (file `PlayNav`) — the screen in the Media/Radio menu: status, the current hint, the track,
  counters, and the "Hints on / off" and "Media list on / off" buttons. Before the first bytes from the phone it
  says "Phone: no data, hook off" when the hook is not on.
- Media list (0.2.0, off by default): the daemon reads NowPlayingUpdate from the same stream and keeps the cluster
  list (KIList, FBlock 0xCA) in step with the track: it shows neighbouring tracks once they have played, otherwise
  "title / n/N artist". Details and open questions — `docs/media-list-carplay-cluster.md`.
- A hint is never guessed: without a maneuver type or distance text from the phone, nothing is shown.
- Nothing is written to the car except the HUDTerminal messages to the cluster/HUD (the same ones the stock
  navigation sends).

`playnav.conf` next to the plugin (optional): `target=auto|both|cluster|hud|6wa` (default `auto`, see below),
`detect_s=30`, `stale_s=60` (0 = never),
`grace_s=8`, `wait_s=3`, `lanes=off|on`, `session_process=mm-ipod` (empty = do not watch; read from
`/proc/<pid>/exefile`), `media=on|off` (media list on at start; off by default), `hook=on|off` (the iAP2 hook;
off by default), `sink=FILE` (tests: append the hudsend arguments to a
file instead of running it; `target=auto` then still asks a fake `hudsend` next to the plugin, without one it
means `both`).
State in `/dev/shmem/playnav/` (RAM): `stream`, `screen.txt`, `playnav.log`, `hook.log` (the hook's log), `hook/`
(the wrapper and the copy of `mm-ipod`), `playnav.pid`, the `off` (hints off)
and `media` (media list on) switches, `yield` (exists = the BMW navigation guides: PlayNav stays out; whatever knows
that state creates it); `hud` exists while a hint is on the HUD (0.2.1: the `apps/hudtach` tachometer
gives way then; the `cluster` and `6wa` targets do not set it); `displays` holds the target `auto` found.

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
`detect_s`. Delete `displays` and restart PlayNav to look afresh. A named target is never probed.
In the emulator the 6WB answers 0x1F with 221 x 158 (as on a car, F10) and instance 2 with 120 x 72.
On some cars instance 2 is hosted by the 6WB itself, so an answer there does not prove HUD hardware: hints to a
missing HUD go nowhere and cost nothing.

## Build and check

```bash
apps/playnav/build.sh                  # daemon + hook + plugin + hudsend -> packages/PlayNav
python3 tools/test.py PlayNav          # host tests: C parse and C messages against nbte.iap2 / nbte.nav, daemon end-to-end
python3 tools/dev.py PlayNav           # build + hot-deploy into the emulator + screen review + tests
python3 tools/carplay_drive.py --app   # a phone-less drive: stream -> check on the cluster side (kombi-sim)
```

The arrow and display-profile tables (`src/pn_arrows.h`) are generated from `sdk/nbte/nav.py`:
`cd framework && python3 -m nbte.nav c-header > ../apps/playnav/src/pn_arrows.h` (a test verifies this).

## Open questions

- The hook for the iAP2 stream on the head unit (T12.4): written, not verified on a car (see above). The first
  run: `hook-on` by hand, then read `/dev/shmem/playnav/hook.log`.
- When the stock BMW navigation is guiding, it must win: PlayNav obeys the `yield` file, but what creates it on a car (a
  detector of the BMW navigation state) is not worked out yet.
- `stale_s=60`, `grace_s=8`, `wait_s=3` and the "route guidance" threshold (5 s) are guesses, to be tuned on a car.
- The route state and lane parameter numbers (route state 1, lane index 16, lanes showing 18; 0x5204: index 1,
  LaneInformation 2 with position 0, status 1, angles 2, highlight 3) are second-hand, like the rest.
- The 6WB lane strip's size and whether `/proc/<pid>/exefile` names mm-ipod on the head unit: to check on a car.
- `target=auto` on a car: whether a car without a HUD answers on instance 2, and whether the cluster refuses
  ImageGetSize before the BMW navigation has set up its handles (then it is asked again every `detect_s`).
- The distance text goes in the display's encoding (ISO-8859-15 on the 6WB: characters it lacks become `?`).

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
