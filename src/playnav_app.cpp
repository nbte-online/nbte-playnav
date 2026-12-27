// playnav_app.cpp - libPlayNav.so: "CarPlay Hints" screen in iDrive (Media/Radio menu) for NBT Evo.
//
// The work is done by the playnav-qnx daemon next to this library (playnav.c): it turns the phone's CarPlay route
// guidance into arrows on the instrument cluster and head-up display, and writes the ready screen text to
// /dev/shmem/playnav/screen.txt. The plugin starts the daemon when the HMI loads it (detached, own process group),
// so hints work without this screen ever being opened; a posted Runnable re-reads the text 4x a second while the
// screen is in use, and otherwise only looks for a review request every 2 s (nbte_dev.hpp).
//
// ids shared with PlayNav.xml:
//   hmiState 300  main: summary line (raDataModel 71), buttons Hints (raAction 41), Track on cluster (raAction 42) and
//                 Lanes (raAction 44) labelled with their state from screen.txt (raDataModel 79..81: "Hints: on";
//                 the iAP2 hook follows Hints), Status (hmiAction 14 -> 320), How it works (hmiAction 13 -> 310),
//                 version label (raDataModel 78)
//   hmiState 320  status: the other lines (raDataModel 72..77)
//   hmiState 330  Position on the HUD (hmiAction 15 from the main screen): note (raDataModel 127), sliders 331..336
//                 (gauge press 101+2i, turn 102+2i, raGaugeModel 121+i): arrow x, y, size, digits x, y, size; own
//                 digits on / off (raAction 113, label raDataModel 128), back to the default place (raAction 114).
//                 Kept in /var/opt/playnav/layout.conf (an update keeps it); while the screen is open the state file
//                 "preview" asks the daemon for a sample hint, so the HUD shows where it goes.
//   hmiState 310  explanation (static labels)
//   focusEvent 60 shows hmiState 300 (the dev hook: state file "open")
// Log: /dev/shmem/playnav-app.log
#include "qnxmini.h"
#include "bmw_pluginapp.hpp"
#include "nbte_apps.hpp"
#include "nbte_dev.hpp"
#include "nbte_firmware.hpp"
#include "nbte_hmiscan.hpp"
#include "nbte_pad.hpp"
#include "pn_arrow_ids.h"
#include "pn_layout.h"

#define PN_APP_VERSION "0.9.0"

namespace {

const unsigned kMainState = 300, kInfoState = 310, kStatusState = 320, kPositionState = 330;
const unsigned kSliderAction0 = 101, kSliderModel0 = 121, kSliderCount = 6;
const unsigned kActDigits = 113, kActReset = 114, kNoteModel = 127, kDigitsModel = 128;
const char* const kLayoutDir = "/var/opt/playnav";
const char* const kLayoutPath = "/var/opt/playnav/layout.conf";
const long kPreviewS = 60;                       // the sample hint stays this long after the last touch
const unsigned kActToggle = 41, kActMedia = 42, kActRestart = 43, kActLanes = 44, kActSong = 45;
const unsigned kLineModel0 = 71, kLineCount = 7, kVersionModel = 78;
const unsigned kButtonModel0 = 79, kButtonCount = 4;   // screen.txt lines 8..11: "Hints: on" etc. on the buttons (T41)
const char* const kStateDir = "/dev/shmem/playnav";
const char* const kLogPath = "/dev/shmem/playnav-app.log";
const unsigned kOpenScreenEvent = 60;            // <focusEvent> whose target is kMainState
const unsigned kPollMs = 250;
const unsigned kIdlePollMs = 2000;               // screen not in use: only the review request is looked at
// The "Route" main-menu tile (pad 350): ids shared with PlayNav.xml and res/make_db.py (PICTURES, same order)
const unsigned kPadModel = 344, kTileImage0 = 58010;
const char* const kTilePictures[] = {PN_ARROW_NAMES, "roundabout", "camera", "none"};
const unsigned kMaxPolls = 4 * 3600 * 4;         // keep refreshing for 4 hours after the screen was last focused

bmw::PluginApp* g_app;
bmw::PluginApp* g_live;
void* g_vtbl[2 + bmw::kVtblSlots];
char g_server[256];
char g_dir[200];                                // the plugin folder: daemon and hudsend
bool g_polling;
unsigned g_polls = kMaxPolls;                    // idle until the screen is focused
char g_shown[1024];
char g_tileShown[128];                            // the tile.txt last put on the pad

void alog(const char* fmt, ...) {
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    int fd = open(kLogPath, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
}

int readText(const char* path, char* buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

void statePath(char* dst, size_t n, const char* name) { snprintf(dst, n, "%s/%s", kStateDir, name); }

// push the lines to the models; skip when nothing changed (4 Hz polling, most reads are identical)
void showLines(bmw::PluginApp* app, const char* text) {
    if (!strcmp(text, g_shown)) return;
    snprintf(g_shown, sizeof g_shown, "%s", text);
    const char* p = text;
    for (unsigned i = 0; i < kLineCount; i++) {
        char line[128];
        size_t j = 0;
        while (*p && *p != '\n' && j + 1 < sizeof line) line[j++] = *p++;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        line[j] = 0;
        app->updateModel(kLineModel0 + i, j ? line : " ");
    }
    for (unsigned i = 0; i < kButtonCount && *p; i++) {   // older daemons write no labels: the XML text stays
        char line[64];
        size_t j = 0;
        while (*p && *p != '\n' && j + 1 < sizeof line) line[j++] = *p++;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        line[j] = 0;
        if (j) app->updateModel(kButtonModel0 + i, line);
    }
}

bool findServer() {
    static const char* const dirs[] = {"/var/opt/hmi/data/ID5/Plugins/PlayNav", "/opt/hmi/ID5/data/rw/Plugins/PlayNav",
                                       "/opt/hmi/ID5/data/ro/Plugins/PlayNav", "/fs/sda0/opt/hmi/ID5/data/rw/Plugins/PlayNav", 0};
    for (int i = 0; dirs[i]; i++) {
        snprintf(g_server, sizeof g_server, "%s/playnav-qnx", dirs[i]);
        if (access(g_server, F_OK) == 0) {
            snprintf(g_dir, sizeof g_dir, "%s", dirs[i]);
            return true;
        }
    }
    g_server[0] = 0;
    return false;
}

int serverPid() {                                // pid of a live server, 0 if none
    char path[128], buf[32];
    statePath(path, sizeof path, "playnav.pid");
    if (readText(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    return pid > 0 && kill(pid, 0) == 0 ? pid : 0;
}

void showStatus(bmw::PluginApp* app) {
    char path[128], text[1024];
    if (!g_server[0] && !findServer()) { showLines(app, "playnav-qnx missing\nReinstall the PlayNav plugin\n\n\n\n"); return; }
    statePath(path, sizeof path, "screen.txt");
    int n = readText(path, text, sizeof text);
    showLines(app, n > 0 && serverPid() ? text : "Hints on cluster\n\n\n\n\nStarting...\n");
}

// ---- BMW navigation guiding (NBT-211): the daemon's "yield" switch -------------------------------------------
// The HMI keeps the head unit navigation's RG_GuidanceActive property (FBlock Navigation, the same value the
// cluster is told) in a proxy object of class CPxyNavigation::CRG_GuidanceActive. Its status handler (vtable slot 6)
// sets byte +0x60 when a status has arrived and stores the bool at +0x78. While it is 1 the BMW navigation draws
// its own arrows on the cluster and HUD: the state file "yield" tells the daemon to keep out until it is 0 again.
// Addresses from HmiMain3D of the 2026 ID5 build; on any other build the check fails and nothing is read.
const nbte::FirmwareWord kGuidanceFirmware[] = {
    {0x3819040, 0x0220eb20u},   // CRG_GuidanceActive vtable slot 6: its status handler
    {0x0220eb20, 0xe92d4830u},  // the handler's first instruction
    {0x0203364c, 0xe92d4830u},  // the bool reader it stores +0x78 with
};
const unsigned kGuidanceVtable[] = {0x3819028};
const unsigned kGuidanceValid = 0x60, kGuidanceActive = 0x78, kGuidanceMax = 4;
const long kGuidanceScanS[] = {10, 120, 600};   // seconds after the plugin start: scan (again) while none found
int g_guidanceFirmware = -1;                     // -1 not checked, 0 other firmware, 1 known
unsigned g_guidanceObjects[kGuidanceMax], g_guidanceCount, g_guidanceScans;
long g_guidanceStart;                            // time() of the first check
int g_guidanceShown = -1;                        // the "yield" file as last written: 1 present, 0 absent

/* 1: the BMW navigation guides, 0: it does not, -1: not known (other firmware, no status yet, object gone). */
int bmwGuidance() {
    unsigned scans = sizeof kGuidanceScanS / sizeof kGuidanceScanS[0];
    long now = (long)time(0);
    if (!g_guidanceStart) g_guidanceStart = now;
    if (g_guidanceFirmware < 0) {
        unsigned bad = 0;
        g_guidanceFirmware = nbte::firmwareMatches(kGuidanceFirmware, sizeof kGuidanceFirmware / sizeof
                                                   kGuidanceFirmware[0], &bad) ? 1 : 0;
        if (!g_guidanceFirmware) alog("BMW guidance: other firmware at %08x, not watched", bad);
    }
    if (g_guidanceFirmware != 1) return -1;
    unsigned live = 0;
    for (unsigned i = 0; i < g_guidanceCount; i++)
        if (nbte::objectAlive(g_guidanceObjects[i], kGuidanceVtable, 1))
            g_guidanceObjects[live++] = g_guidanceObjects[i];
    g_guidanceCount = live;
    if (!g_guidanceCount && g_guidanceScans < scans && now - g_guidanceStart >= kGuidanceScanS[g_guidanceScans]) {
        g_guidanceScans++;              /* a scan of the HMI heap takes over a second: only these few times */
        g_guidanceCount = nbte::findObjects(kGuidanceVtable, 1, g_guidanceObjects, kGuidanceMax);
        alog("BMW guidance: scan %u found %u (%08x)", g_guidanceScans, g_guidanceCount,
             g_guidanceCount ? g_guidanceObjects[0] : 0u);
    }
    int state = -1;
    for (unsigned i = 0; i < g_guidanceCount; i++) {
        const unsigned char* object = reinterpret_cast<const unsigned char*>(g_guidanceObjects[i]);
        if (object[kGuidanceValid] != 1) continue;
        if (object[kGuidanceActive] == 1) return 1;
        state = 0;
    }
    return state;
}

/* The daemon reads "yield" (playnav.c): present while the BMW navigation guides. Written only on a change. */
void watchGuidance() {
    int guiding = bmwGuidance() == 1;
    if (guiding == g_guidanceShown) return;
    char path[128];
    statePath(path, sizeof path, "yield");
    if (guiding) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) return;
        write(fd, "bmw-nav\n", 8);
        close(fd);
    } else if (unlink(path) != 0 && g_guidanceShown != -1) {
        return;
    }
    if (g_guidanceShown != -1 || guiding) alog("BMW guidance: %s", guiding ? "on, hints give way" : "off");
    g_guidanceShown = guiding;
}

// ---- polling (bmw::Runnable stand-in: vtable D1, D0, run) ------------------------------------------------------
struct PollRunnable { void** vptr; };
PollRunnable g_poll;
void* g_pollVtbl[5];
void runnableNoop(void*) {}

/* Screen reviews in the emulator (nbte_dev.hpp): the state file "open" shows the app's screen. */
void openOnRequest(bmw::PluginApp* app) {
    char path[128];
    statePath(path, sizeof path, "open");
    if (!nbte::requested(path)) return;
    alog("open: focusEvent %u", kOpenScreenEvent);
    app->triggerEvent(kOpenScreenEvent);
}

// tile.txt of the daemon is "<picture>\n<text>\n"; an unknown picture name shows the "none" arrow
void showTile(bmw::PluginApp* app, const char* tile) {
    if (!strcmp(tile, g_tileShown)) return;
    snprintf(g_tileShown, sizeof g_tileShown, "%s", tile);
    const unsigned count = sizeof kTilePictures / sizeof kTilePictures[0];
    const char* newline = strchr(tile, '\n');
    size_t nameLength = newline ? (size_t)(newline - tile) : strlen(tile);
    unsigned picture = count - 1;
    for (unsigned i = 0; i < count; i++)
        if (strlen(kTilePictures[i]) == nameLength && !strncmp(kTilePictures[i], tile, nameLength)) picture = i;
    if (picture == count - 1) {                  // no route: an empty card, like the stock navigation card
        nbte::PadRow().image(0).text(" ").flag(false).text(" ").show(app, kPadModel);
        return;
    }
    char line[128];
    snprintf(line, sizeof line, "%s", newline ? newline + 1 : " ");
    char* end = strchr(line, '\n');
    if (end) *end = 0;
    nbte::PadRow().image(kTileImage0 + picture).text(" ").flag(true).wtext(line).show(app, kPadModel);
}

void pollTile(bmw::PluginApp* app) {
    char path[128], tile[128];
    statePath(path, sizeof path, "tile.txt");
    if (readText(path, tile, sizeof tile) > 0) showTile(app, tile);
}

void pollRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app) { g_polling = false; return; }
    openOnRequest(app);
    pollTile(app);                               // the tile is on the home screen: kept fresh also when idle
    watchGuidance();
    bool inUse = g_polls < kMaxPolls;
    if (inUse) { showStatus(app); ++g_polls; }
    app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), inUse ? kPollMs : kIdlePollMs);
}

void keepPolling(bmw::PluginApp* app) {
    if (g_polling) return;                       // one Runnable in flight at a time (it is a single static object)
    if (!g_pollVtbl[4]) {
        g_pollVtbl[2] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[4] = reinterpret_cast<void*>(&pollRun);
        g_poll.vptr = g_pollVtbl + 2;
    }
    g_polling = true;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), kPollMs);
}

void startPolling(bmw::PluginApp* app) {         // the screen is in use: refresh it 4x a second from now on
    g_polls = 0;
    keepPolling(app);
}

// Start the daemon directly (no shell; system() fails inside HmiMain3D): stdio on /dev/null, own process group,
// default signal dispositions and an empty mask, so it outlives the screen and ignores HMI's signal setup.
int spawnServer() {
    int nullfd = open("/dev/null", O_RDWR);
    if (nullfd < 0) { alog("open /dev/null failed, errno %d", qm_errno); return -1; }
    int fdmap[3] = {nullfd, nullfd, nullfd};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    char arg0[] = "playnav-qnx";
    char arg1[] = "serve";
    char arg2[] = "--dir";
    char* argv[] = {arg0, arg1, arg2, g_dir, 0};
    char env0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    char env1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib";
    static char env2[80];
    char* envp[] = {env0, env1, 0, 0};
    const char* sock = getenv("SOCK");               // the emulator's network stack is not the default one
    if (sock && strlen(sock) < sizeof env2 - 6) {
        snprintf(env2, sizeof env2, "SOCK=%s", sock);
        envp[2] = env2;
    }
    int pid = spawn(g_server, 3, fdmap, &inh, argv, envp);
    int err = qm_errno;
    close(nullfd);
    alog("spawn(%s serve) -> %d", g_server, pid);
    if (pid <= 0) alog("spawn errno %d", err);
    return pid;
}

void ensureServer() {
    if (!g_server[0] && !findServer()) return;
    if (serverPid()) return;
    mkdir(kStateDir, 0777);
    spawnServer();
}

// ---- Position on the HUD ----------------------------------------------------------------------------------------
// Slider i -> a field of the layout; the slider runs 0..hi-lo. "up/down" sliders are turned round: right = up.
// step = the raGaugeModel increment in PlayNav.xml (121..126): keep the two in step.
struct Slider { int pn_layout::*field; int lo, hi; bool up; int step; };
const Slider kSliders[kSliderCount] = {
    {&pn_layout::arrow_x, -40, 40, false, 2}, {&pn_layout::arrow_y, -40, 40, true, 2},
    {&pn_layout::arrow_size, 60, 140, false, 5}, {&pn_layout::digits_x, 0, 120, false, 2},
    {&pn_layout::digits_y, 0, 90, true, 2}, {&pn_layout::digits_size, 8, 40, false, 1}};
int sliderOf(unsigned i, int v) { const Slider& s = kSliders[i]; return s.up ? s.hi - v : v - s.lo; }
int valueOf(unsigned i, int slider) {
    const Slider& s = kSliders[i];
    if (slider < 0) slider = 0;
    if (slider > s.hi - s.lo) slider = s.hi - s.lo;
    return s.up ? s.hi - slider : s.lo + slider;
}

struct pn_layout g_layout;
unsigned g_sliderLogs;                           // the first values only: the log stays small

void readLayout() {
    char text[256];
    if (readText(kLayoutPath, text, sizeof text) < 0) text[0] = 0;
    pn_layout_parse(&g_layout, text);
}

bool saveLayout() {                               // whole file through a temp name: never half written
    char text[256], tmp[96];
    int n = pn_layout_format(&g_layout, text, sizeof text);
    if (n < 0) return false;
    mkdir(kLayoutDir, 0775);
    snprintf(tmp, sizeof tmp, "%s.tmp", kLayoutPath);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (fd < 0) { alog("layout: cannot write %s, errno %d", tmp, qm_errno); return false; }
    bool ok = write(fd, text, (size_t)n) == n;
    close(fd);
    if (!ok || rename(tmp, kLayoutPath) != 0) { alog("layout: save failed, errno %d", qm_errno); unlink(tmp); return false; }
    return true;
}

void setPreview(long until) {                     // 0: off
    char path[128], text[32];
    statePath(path, sizeof path, "preview");
    if (!until) { unlink(path); return; }
    mkdir(kStateDir, 0777);
    int n = snprintf(text, sizeof text, "%ld\n", until);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) { write(fd, text, (size_t)n); close(fd); }
}

void showPosition(bmw::PluginApp* app, bool saved) {
    char note[96];
    if (!saved) snprintf(note, sizeof note, "Could not save the position");
    else snprintf(note, sizeof note, "Arrow %+d %+d %d%%  Digits %s", g_layout.arrow_x, -g_layout.arrow_y,
                  g_layout.arrow_size, g_layout.digits ? "own" : "display's");
    app->updateModel(kNoteModel, note);
    app->updateModel(kDigitsModel, g_layout.digits ? "Own digits: on" : "Own digits: off");
}

void showSliders(bmw::PluginApp* app) {
    for (unsigned i = 0; i < kSliderCount; i++)
        app->updateModel(kSliderModel0 + i, sliderOf(i, g_layout.*kSliders[i].field));
}

void layoutChanged() {
    bool saved = saveLayout();
    showPosition(g_live, saved);
    setPreview((long)time(0) + kPreviewS);
    ensureServer();
}

// While the gauge turns, its changeAction value is the old one plus or minus 1 (40 -> 42 arrives as 41, 40 -> 45 as 41):
// only the press that ends the edit gives the gauge's real value. A turn is taken as whole steps from where the
// slider was, so the HUD preview and layout.conf follow the knob and never get the in-between values.
int turnedTo(int from, int reported, int step) {
    int d = reported - from;
    if (!d || step <= 1) return reported;
    int k = ((d < 0 ? -d : d) + step - 1) / step;
    return from + (d < 0 ? -k : k) * step;
}

void onSliderValue(unsigned i, const bmw::Parcel& args, bool press) {
    int reported = 0;
    if (!g_live || !args.readInt32(reported)) return;
    int slider = press ? reported : turnedTo(sliderOf(i, g_layout.*kSliders[i].field), reported, kSliders[i].step);
    int value = valueOf(i, slider);
    if (g_sliderLogs < 40) { g_sliderLogs++; alog("slider %u %s %d -> %d", i, press ? "press" : "turn", reported, slider); }
    setPreview((long)time(0) + kPreviewS);
    if (g_layout.*kSliders[i].field == value) return;
    g_layout.*kSliders[i].field = value;
    layoutChanged();
}
template <unsigned I, bool Press> bool onSlider(void*, const bmw::Parcel& args) {
    onSliderValue(I, args, Press);
    return true;
}

bool onDigits(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    g_layout.digits = !g_layout.digits;
    alog("layout: own digits %s", g_layout.digits ? "on" : "off");
    layoutChanged();
    return true;
}

bool onReset(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    pn_layout_defaults(&g_layout);
    alog("layout: back to the default place");
    showSliders(g_live);
    layoutChanged();
    return true;
}

bool onPositionFocus(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    ensureServer();
    readLayout();
    showSliders(g_live);
    showPosition(g_live, true);
    setPreview((long)time(0) + kPreviewS);
    return true;
}

bool onOtherFocus(void*, const bmw::Parcel&) { setPreview(0); return true; }

// ---- handlers -----------------------------------------------------------------------------------------------
// The daemon looks for its switch files in the state folder five times a second.
// Save explicit zeroes too: a media=on default must not undo the owner's choice.
bool flipSwitch(const char* name) {
    char path[128], saved[128], tmp[136];
    mkdir(kStateDir, 0777);
    mkdir(kLayoutDir, 0775);
    statePath(path, sizeof path, name);
    snprintf(saved, sizeof saved, "%s/%s", kLayoutDir, name);
    snprintf(tmp, sizeof tmp, "%s.tmp", saved);
    bool enable = access(path, F_OK) != 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    bool ok = fd >= 0 && write(fd, enable ? "1" : "0", 1) == 1;
    if (fd >= 0 && close(fd) != 0) ok = false;
    if (!ok || rename(tmp, saved) != 0) {
        unlink(tmp);
        alog("cannot save %s", saved);
        return !enable;
    }
    if (!enable) unlink(path);
    else {
        fd = open(path, O_WRONLY | O_CREAT, 0666);
        if (fd >= 0) close(fd);
    }
    return access(path, F_OK) == 0;
}
// Hints on / off: the file "off".
bool onToggle(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    alog(flipSwitch("off") ? "hints off" : "hints on");
    ensureServer();
    startPolling(g_live);
    return true;
}
// Media list on / off: the file "media".
bool onMedia(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    alog(flipSwitch("media") ? "media list on" : "media list off");
    ensureServer();
    startPolling(g_live);
    return true;
}
// Lane row on / off: the file "lanes".
bool onLanes(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    alog(flipSwitch("lanes") ? "lanes on" : "lanes off");
    ensureServer();
    startPolling(g_live);
    return true;
}
// The track on the HUD on / off: the file "song".
bool onSong(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    alog(flipSwitch("song") ? "track on the HUD on" : "track on the HUD off");
    ensureServer();
    startPolling(g_live);
    return true;
}
// "Restart CarPlay" (NBT-211): the HMI may not signal mm-ipod, so the time of the press goes to a request file that
// the iAP2 hook inside mm-ipod reads (pn_hook.c): it ends mm-ipod and the head unit starts a new CarPlay session.
// Without the hook in mm-ipod (hints off, or the hook went in after CarPlay started) nothing reads it; the hook drops
// a request older than 15 s, so a forgotten one never ends a later session.
bool onRestart(void*, const bmw::Parcel&) {
    char path[128], text[24];
    statePath(path, sizeof path, "restart-carplay");
    int n = snprintf(text, sizeof text, "%ld\n", (long)time(0));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { alog("restart CarPlay: %s not writable", path); return true; }
    write(fd, text, (size_t)n);
    close(fd);
    alog("restart CarPlay asked");
    return true;
}
bool onMainFocus(void*, const bmw::Parcel&) {
    setPreview(0);                               // back from Position on the HUD: the sample hint goes
    if (g_live) { ensureServer(); g_shown[0] = 0; showStatus(g_live); startPolling(g_live); }
    return true;
}

void addAction(bmw::PluginApp* self, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    bmw::ActionDelegate d;
    d.object = self;
    d.stub = stub;
    self->addHandler(id, d);
}

bool appOnInit(bmw::PluginApp* self) {
    g_live = self;
    g_polling = false;                           // a hot reload keeps the statics, not the posted poll
    addAction(self, kActToggle, &onToggle);
    addAction(self, kActMedia, &onMedia);
    addAction(self, kActLanes, &onLanes);
    addAction(self, kActSong, &onSong);
    addAction(self, kActRestart, &onRestart);
    bmw::ActionDelegate f;
    f.object = self;
    f.stub = &onMainFocus;
    self->addHandler(kMainState, bmw::kHandlerFocus, f);
    f.stub = &onPositionFocus;
    self->addHandler(kPositionState, bmw::kHandlerFocus, f);
    f.stub = &onOtherFocus;
    self->addHandler(kInfoState, bmw::kHandlerFocus, f);
    self->addHandler(kStatusState, bmw::kHandlerFocus, f);
    static bool (*const presses[kSliderCount])(void*, const bmw::Parcel&) = {
        &onSlider<0, true>, &onSlider<1, true>, &onSlider<2, true>, &onSlider<3, true>, &onSlider<4, true>,
        &onSlider<5, true>};
    static bool (*const turns[kSliderCount])(void*, const bmw::Parcel&) = {
        &onSlider<0, false>, &onSlider<1, false>, &onSlider<2, false>, &onSlider<3, false>, &onSlider<4, false>,
        &onSlider<5, false>};
    for (unsigned i = 0; i < kSliderCount; i++) {
        addAction(self, kSliderAction0 + 2 * i, presses[i]);       // press: the real value
        addAction(self, kSliderAction0 + 2 * i + 1, turns[i]);     // turn: only 1 past the old value
    }
    addAction(self, kActDigits, &onDigits);
    addAction(self, kActReset, &onReset);
    readLayout();
    bool ok = self->onInit();
    findServer();
    self->updateModel(kVersionModel, "PlayNav " PN_APP_VERSION);
    showLines(self, g_server[0] ? "Hints on cluster\n\n\n\n\nStarting...\n" : "playnav-qnx missing\n\n\n\n\n\n");
    showTile(self, "none\nNo route\n");
    ensureServer();
    keepPolling(self);
    alog("onInit -> %d, server %s", (int)ok, g_server[0] ? g_server : "(missing)");
    return ok;
}

void appOnError(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    alog("onError %u: %s", code, s ? s : "(null)");
}

void appOnFinalize(bmw::PluginApp* self) {
    alog("onFinalize");
    setPreview(0);
    g_live = 0;
    self->onFinalize();
}

bmw::PluginApp* createApp(bmw::IDispatcher& dispatcher, const char* name, const bmw::Bundle& params,
                          const bmw::Bundle& config) {
    alog("create(%s) PlayNav " PN_APP_VERSION, name ? name : "(null)");
    if (g_app) return 0;
    void* mem = ::operator new(bmw::kPluginAppStorage);
    memset(mem, 0, bmw::kPluginAppStorage);
    bmw::PluginApp* app = new (mem) bmw::PluginApp(dispatcher, bmw::BasicString<char>(name ? name : "PlayNav"), 1, 0,
                                                   bmw::RHMI_INTERFACE_VERSION_1, params, config);
    void** base = *reinterpret_cast<void***>(app);
    memcpy(g_vtbl, base - 2, sizeof g_vtbl);
    g_vtbl[2 + bmw::kSlotOnInit] = reinterpret_cast<void*>(&appOnInit);
    g_vtbl[2 + bmw::kSlotOnError] = reinterpret_cast<void*>(&appOnError);
    g_vtbl[2 + bmw::kSlotOnFinalize] = reinterpret_cast<void*>(&appOnFinalize);
    *reinterpret_cast<void***>(app) = g_vtbl + 2;
    g_app = app;
    return app;
}

void destroyApp(void* app) {
    alog("destroy(%p)", app);
    if (!app) return;
    g_live = 0;
    void** vt = *reinterpret_cast<void***>(app);
    reinterpret_cast<void (*)(void*)>(vt[1])(app);   // deleting destructor
    if (app == g_app) g_app = 0;
}

} // namespace

// Lets the Apps list show this screen (nbte_apps.hpp).
NBTE_OPEN_SCREEN(g_live, kOpenScreenEvent)

extern "C" __attribute__((visibility("default"))) PluginAppInfo pluginAppInfo = {
    1, 0, "CarPlay Hints", "bmwssh", 1, &createApp, &destroyApp
};
