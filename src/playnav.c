/* playnav.c - CarPlay turn-by-turn hints on the instrument cluster and head-up display: the head unit side.
 *
 * iPhone --iAP2 route guidance--> head unit's iAP2 process + libpnhook.so (pn_hook.c, see below) -->
 * the file <state>/stream (phone-to-accessory bytes, appended) --> this daemon: decode (pn_iap2.c), and for every
 * new hint run hudsend (sdk/native/hudsend) with the HUDTerminal messages (pn_nav.c). The display firmware draws the
 * arrow and the distance itself, the same way it does for the stock navigation.
 * With media=on the track the phone plays goes to the cluster's media list the same way (pn_list.c, KIList): the
 * title with its neighbours in the play queue once they were played, else title and artist. For that hudsend
 * hosts FBlock 0xCA on the head unit; off by default until it is known not to clash with the stock HMI on a car
 * (docs/media-list-carplay-cluster.md). Nothing else is sent to the car.
 *
 *   playnav-qnx serve  [--state DIR] [--dir PLUGIN_DIR]   run (foreground; the HMI plugin spawns it detached)
 *   playnav-qnx stop   [--state DIR]                      hides the hint, then ends the daemon
 *   playnav-qnx status [--state DIR]                      print the screen text
 *   playnav-qnx grab   [--state DIR] [--dir PLUGIN_DIR]   one frame of the screen into <state>/unknown-N.txt (the
 *                                                         daemon starts it for the record, below)
 *   playnav-qnx hook-on | hook-off | hook-status [--state DIR] [--dir PLUGIN_DIR]     the iAP2 hook, see below
 *
 * PLUGIN_DIR holds hudsend. Optional /var/opt/playnav/playnav.conf (key=value):
 *   target=auto | both | cluster | hud | 6wa   which displays (nbte.nav profiles); default auto: the displays
 *                                         that answer (see detect_displays), kept in <state>/displays
 *   stale_s=60                            hide the hint after this long without route guidance from the phone
 *                                         (media updates do not count; the media list goes after as long without
 *                                         any bytes); 0 = never
 *   grace_s=8                             keep the last hint this long while the phone has no maneuver list or is
 *                                         between routes (iOS sends route state 0 / rerouting between two routes)
 *   wait_s=3                              keep the last hint this long while the new current maneuver is named but
 *                                         not described yet (its ManeuverUpdate comes after the RouteGuidanceUpdate)
 *   lanes=on | off                        the lane row in the 6WB lane cells of the cluster and the HUD, before the
 *                                         owner used the screen's switch; default on
 *   song=on | off                         the playing track on the 6WB HUD (the street line), before the owner used
 *                                         the screen's switch; default on
 *   song_s=8                              for so many seconds after it changed; 0 = never
 *   street=off | on                       street after the maneuver on the 6WB cluster and HUD, default off
 *   session_process=mm-ipod               the iAP2 process: when it was running and is gone, the CarPlay session
 *                                         ended and the hint goes at once; empty = do not watch (default on QNX
 *                                         mm-ipod, on the host empty)
 *   detect_s=30                           target=auto: look for the displays again this long after none (or an
 *                                         unsure cluster) was found or a send was not taken
 *   proc=/proc                            tests: where the processes are listed (<proc>/<pid>/exefile)
 *   record=on | off                       while Diag is installed next to PlayNav: each maneuver type that has no
 *                                         arrow of its own (off-ramp, keep left, arrival...) once per start into
 *                                         <record_dir>/maneuvers.log (type, angle, numeric parameters, lanes; no
 *                                         road names), with a frame of the CarPlay screen (up to 4, in the state
 *                                         dir, RAM): the Diag page shows both. The frame can show the map: it goes
 *                                         to the admin page of this car only, never anywhere public
 *   record_dir=/var/opt/playnav           where maneuvers.log is kept (stops at 32 KB)
 *   media=off | on                        the playing track on the cluster's media list at start; default off
 *   hook=auto | off | on                  the iAP2 hook follows the hints switch (in while hints are on, out when
 *                                         they are switched off); off = never touched; on = auto (older configs)
 *   hook_binary=PATH                      tests: the binary to wrap instead of /opt/conn/bin/carplay/mm-ipod
 *   sink=FILE                             tests: append the hudsend arguments to FILE instead of running hudsend
 *                                         (media list lines start with "-H ca@102"); target=auto still asks
 *                                         <dir>/hudsend (a fake one) for the displays, without one it means both
 *   hudtach=DIR                           tests: the HUD tachometer's state folder (default /dev/shmem/hudtach)
 * State dir (default /dev/shmem/playnav, RAM): playnav.pid, stream, screen.txt, tile.txt, playnav.log, unknown-N.txt
 * (record=, frames in base64 PPM), hook.log
 * (written by the hook inside mm-ipod), hook/ (wrapper and copy), and the switches:
 *   off    exists = hints are switched off (the screen's button creates and removes it)
 *   hook-flip  exists = turn the iAP2 hook over once: the daemon removes it and turns the hook on when it is off,
 *          off when it is on (like hook-on / hook-off; the link is in RAM). No button since 0.5.3: hook=auto
 *   media  exists = the media list is switched on (the screen's second button; media=on sets the initial default)
 *   lanes  exists = the lane row is switched on (the screen's third button; lanes= sets the initial default)
 *   song   exists = the track on the HUD is switched on (the screen's fourth button; song= sets the initial default)
 *   shown  exists = something of ours is on the displays: 1 a hint, "song" the track (hidden at the next start)
 *   hud    exists = a hint or the track is on the HUD (apps/hudtach gives way); PlayNav creates and removes it
 *   yield  exists = the BMW navigation guides on the cluster: PlayNav hides its hint and stays out until it is
 *          gone (the screen plugin creates it from the HMI's RG_GuidanceActive value; the daemon only reads it)
 *   displays  target=auto: the target found (delete it and restart PlayNav to look again)
 *   hold   exists = screen.txt is left alone (tools/screen_review.py in the emulator; nothing creates it on a car)
 * The stream file is emptied once it is read to its end and has grown past 256 KB: read to the end once more just
 * before, under a write lock, so a packet appended meanwhile is not cut away. Where there are no file locks (QNX
 * /dev/shmem) the daemon leaves the file alone: the writer starts it over (libpnhook.so past 1 MB).
 * At start an old stream is skipped when session_process is set and not running (the session that wrote it is over).
 * The hint goes at once when the route is finished (route state arrived), the session ends (link resync, the iAP2
 * process gone), hints are switched off, the BMW navigation takes the cluster, or the phone is silent for stale_s.
 *
 * The hook (T12.4): the stock head unit never asks the iPhone for route guidance, so <state>/stream stays empty
 * unless libpnhook.so (pn_hook.c) is loaded into its iAP2 process, mm-ipod. hook=on, or "playnav-qnx hook-on", puts
 * a wrapper script in front of mm-ipod with a path manager link (ln -sP): the script sets LD_PRELOAD and runs a copy
 * of the original binary. Wrapper and copy live in <state>/hook (RAM) and the link is gone after a restart of the
 * head unit, so nothing is written to the car's flash. It applies from mm-ipod's next start (the next CarPlay
 * connection). Off by default and NOT VERIFIED ON A CAR: the app stays development=yes. If CarPlay does not start
 * with the hook, "playnav-qnx hook-off" or a restart of the head unit brings the stock state back.
 */
#include "pn_nav.h"
#include "nbte_power.h"
#include "nbte_tileinfo.h"     /* the live line of the tile on App Installer's Home */
#ifndef QNX_TARGET
#include <errno.h>              /* stream_lock: host builds have file locks */
#include <sys/wait.h>           /* run_hudsend_out: fork/waitpid */
#endif
#include "pn_list.h"
#include "pn_screen.h"

#define PN_VERSION "0.9.1"
#define PROCESS_CHECK_S 2
#define PROCESS_SEARCH_S 4              /* looking through all processes costs more: while there is no session */
#define POLL_MS 200                  /* one round while a hint or a song is shown, and a while after */
#define IDLE_MS 500                  /* one round while there is nothing to show */
#define SETTLE_MS 10000
#define LAYOUT_DEFAULT "/var/opt/playnav/layout.conf"   /* outside the plugin folder: an update keeps it */
#define LAYOUT_MS 1000                                  /* re-read this often */
#define STREAM_LIMIT (256 * 1024)
#define RETRY_S 3                    /* wait this long after a failed send */
#define PROBE_TIMEOUT "6"            /* hudsend -t: a display that is waking up takes its time */
#define HUDSEND_MESSAGES 64         /* HS_MAX_MESSAGES of hudsend: more in one call is refused */
#define SEND_TIMEOUT "3"             /* a whole hint takes about a second when every message is answered */
#define SIGNAL_TERMINATE 15
#define RECORD_TYPES 32              /* each maneuver type is recorded once per start */
#define RECORD_LIMIT (32 * 1024)     /* maneuvers.log stops growing here: it lives on flash */
#define RECORD_FRAMES 4              /* frames kept in the state dir (RAM): unknown-1.txt .. unknown-4.txt */
#define FRAME_SHRINK 3               /* 1440 x 540 -> 480 x 180: the turn card stays readable, the file ~350 KB */

static char g_state[160] = "/dev/shmem/playnav";
static char g_layout_path[200] = LAYOUT_DEFAULT;
static char g_layout_text[512] = "-";       /* the file as last read ("-" = never) */
static int g_redraw;                        /* the layout changed: the next hint goes out whole */
static char g_dir[200] = ".";
static char g_target[16] = "both";   /* the target hints go to now; with target=auto the detected one, "" none */
static int g_auto = 1;               /* target=auto (default): find the displays (detect_displays) */
static long g_detect_again_s = 30;   /* detect_s= */
static long g_detect_at;             /* auto: when to look for the displays (again); -1 not planned */
static char g_displays[16] = "searching";   /* auto: what the screen shows in place of the target */
static char g_sink[200];
static char g_hudtach[160] = "/dev/shmem/hudtach";   /* the tachometer's state folder: hudtach.pid, yielded */
static int g_waze = 1;               /* waze=on: read the CarPlay picture while the phone sends no maneuvers; off;
                                      * always: read it whatever the phone says */
static char g_waze_frame[200];       /* waze_frame=PATH: read this PPM instead of the screen (tests, emulator) */
static char g_waze_record[200];      /* waze_record=DIR: keep the frames whose reading changed (up to 300) */
static long g_waze_poll_ms = 500;    /* waze_poll_ms= */
static int g_waze_pid;               /* the child reading the picture (playnav-qnx waze), 0 none */
static int g_record = 1;             /* record=on: maneuvers without an arrow of their own go to the record (and a
                                      * frame of the screen with them), while Diag is installed; off */
static char g_record_dir[200] = "/var/opt/playnav";   /* record_dir=: where maneuvers.log is kept (flash) */
static int g_recorded[RECORD_TYPES];  /* maneuver types recorded since the start */
static int g_recorded_count;
static int g_grab_pid;               /* the child saving a frame (playnav-qnx grab), 0 none */
static char g_self[200];             /* this program, to start the child */
static long g_stale_s = 60;
static long g_grace_s = 8, g_wait_s = 3;
static int g_lanes = 1;              /* lanes=on: the switch before the owner used it */
static int g_song = 1;               /* song=on: the same for the track on the HUD */
static long g_song_s = 8;
static int g_tx4;                    /* hudsend gets -x 4: the cluster refused transmission type 0 (code 41) */
#ifdef QNX_TARGET
static char g_session_process[48] = "mm-ipod";
#else
static char g_session_process[48];
#endif
static char g_proc[200] = "/proc";
static int g_session_alive;          /* the iAP2 process was seen running */
static long g_process_checked;
static long g_lost_at = -1;          /* when the shown hint stopped coming from the phone */
static int g_lanes_shown;
static struct pn_lane_cells g_lane_cells;      /* the lane cells on the displays */
static struct pn_lane_set g_shown_lanes;

static struct pn_session g_session;
static long g_stream_offset;
static long g_last_bytes = -1;       /* time of the last bytes from the phone */
static long g_last_guidance = -1;    /* time of the last route guidance message (0x5201/0x5202/0x5204) */
static unsigned long g_guidance_seen;  /* g_session.guidance_messages when g_last_guidance was set */
static int g_shown;                  /* a hint is on the displays */
static struct pn_hint g_shown_hint;
static unsigned long g_sent, g_failed;
static long g_retry_at;
static char g_result[64];
static char g_last_screen[PN_SCREEN_BYTES];
static volatile int g_stop;
static char g_args[PN_MAX_ARGS][PN_ARG_BYTES];

static int g_media;                  /* media=on */
static int g_hook = 1;               /* hook=auto|on: follows the hints switch; 0: hook=off */
static char g_hook_binary[200] = "/opt/conn/bin/carplay/mm-ipod";
static int g_track_shown;            /* the media list is on the cluster */
static struct pn_track g_shown_track;
static int g_song_shown;             /* the track is on the HUD */
static char g_song_text[PN_SONG_BYTES];        /* what its line says */
static int g_media_error;            /* the last list was not sent: hudsend's exit code, -1 it did not run */
static long g_media_retry_at;
static char g_list_args[PN_LIST_ARGS][PN_LIST_ARG_BYTES];

/* ---- helpers ------------------------------------------------------------------------------------------------ */
static void path_in_state(char *out, size_t capacity, const char *name)
{
    snprintf(out, capacity, "%s/%s", g_state, name);
}

static int state_has(const char *name)
{
    char path[200];
    path_in_state(path, sizeof path, name);
    return access(path, 0) == 0;
}

static void log_line(const char *format, ...)
{
    char line[300], path[200];
    va_list ap;
    int n, fd;
    va_start(ap, format);
    n = vsnprintf(line, sizeof line - 1, format, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int)sizeof line - 2)
        n = (int)sizeof line - 2;
    line[n++] = '\n';
    path_in_state(path, sizeof path, "playnav.log");
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0 && lseek(fd, 0, SEEK_END) > 64 * 1024) {
        close(fd);
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    }
    if (fd >= 0) {
        write(fd, line, (size_t)n);
        close(fd);
    }
}

static int read_small(const char *path, char *out, int capacity)
{
    int fd = open(path, O_RDONLY), n;
    if (fd < 0)
        return -1;
    n = (int)read(fd, out, (size_t)capacity - 1);
    close(fd);
    if (n < 0)
        n = 0;
    out[n] = 0;
    return n;
}

/* /dev/shmem on QNX 6.5 has no rename(): overwrite in place with one write() and cut the tail, never truncate
 * first, so a reader polling the file sees the old or the new text, not an empty file. */
static void write_whole(const char *path, const char *text)
{
    size_t n = strlen(text);
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
        return;
    write(fd, text, n);
    ftruncate(fd, (off_t)n);
    close(fd);
}

static void trim(char *s)
{
    int n = (int)strlen(s), i = 0;
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    while (s[i] == ' ' || s[i] == '\t')
        i++;
    if (i)
        memmove(s, s + i, (size_t)(n - i + 1));
}

static char owner_dir[200] = "/var/opt/playnav";

/* Copy across filesystems, publishing only a complete file. Keep the original as a fallback. */
static void config_path(char *path, size_t cap)
{
    char old[260], tmp[260], buf[1024];
    int src, dst, n = -1;
    snprintf(path, cap, "%s/playnav.conf", owner_dir);
    if (access(path, 0) == 0) return;
    snprintf(old, sizeof old, "%s/playnav.conf", g_dir);
    src = open(old, O_RDONLY);
    if (src < 0) return;
    mkdir(owner_dir, 0775);
    snprintf(tmp, sizeof tmp, "%s/playnav.tmp.%d", owner_dir, (int)getpid());
    dst = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (dst >= 0) {
        while ((n = (int)read(src, buf, sizeof buf)) > 0)
            if (write(dst, buf, (size_t)n) != n) break;
        if (close(dst) != 0) n = -1;
    }
    close(src);
    if (access(path, 0) == 0 || n != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        if (access(path, 0) != 0) snprintf(path, cap, "%s", old);
    }
}

static void restore_switch(const char *name, int initial)
{
    char saved[240], mirror[200], value[4];
    snprintf(saved, sizeof saved, "%s/%s", owner_dir, name);
    path_in_state(mirror, sizeof mirror, name);
    if (read_small(saved, value, sizeof value) > 0) {
        if (value[0] == '0') {
            unlink(mirror);
            return;
        }
        initial = value[0] == '1';
    }
    if (initial) write_whole(mirror, "");
}

static void load_config(void)
{
    char path[260], text[1024];
    char *line = text;
    config_path(path, sizeof path);
    if (read_small(path, text, sizeof text) < 0)
        return;
    while (line && *line) {
        char *next = strchr(line, '\n'), *equals;
        if (next)
            *next++ = 0;
        equals = strchr(line, '=');
        if (equals && line[0] != '#') {
            char *key = line, *value = equals + 1;
            *equals = 0;
            trim(key);
            trim(value);
            if (!strcmp(key, "target") && strlen(value) < sizeof g_target) {
                g_auto = !strcmp(value, "auto");
                if (!g_auto)
                    snprintf(g_target, sizeof g_target, "%s", value);
            }
            else if (!strcmp(key, "stale_s"))
                g_stale_s = strtol(value, 0, 10);
            else if (!strcmp(key, "media"))
                g_media = !strcmp(value, "on");
            else if (!strcmp(key, "grace_s"))
                g_grace_s = strtol(value, 0, 10);
            else if (!strcmp(key, "wait_s"))
                g_wait_s = strtol(value, 0, 10);
            else if (!strcmp(key, "lanes"))
                g_lanes = !strcmp(value, "on");
            else if (!strcmp(key, "song"))
                g_song = !strcmp(value, "on");
            else if (!strcmp(key, "song_s"))
                g_song_s = strtol(value, 0, 10);
            else if (!strcmp(key, "street"))
                pn_street = !strcmp(value, "on");
            else if (!strcmp(key, "session_process") && strlen(value) < sizeof g_session_process)
                snprintf(g_session_process, sizeof g_session_process, "%s", value);
            else if (!strcmp(key, "detect_s"))
                g_detect_again_s = strtol(value, 0, 10) > 0 ? strtol(value, 0, 10) : 30;
            else if (!strcmp(key, "proc"))
                snprintf(g_proc, sizeof g_proc, "%s", value);
            else if (!strcmp(key, "hook"))
                g_hook = strcmp(value, "off") != 0;
            else if (!strcmp(key, "hook_binary") && strlen(value) < sizeof g_hook_binary)
                snprintf(g_hook_binary, sizeof g_hook_binary, "%s", value);
            else if (!strcmp(key, "layout") && strlen(value) < sizeof g_layout_path)
                snprintf(g_layout_path, sizeof g_layout_path, "%s", value);
            else if (!strcmp(key, "sink"))
                snprintf(g_sink, sizeof g_sink, "%s", value);
            else if (!strcmp(key, "hudtach") && strlen(value) < sizeof g_hudtach)
                snprintf(g_hudtach, sizeof g_hudtach, "%s", value);
            else if (!strcmp(key, "waze"))
                g_waze = !strcmp(value, "off") ? 0 : !strcmp(value, "always") ? 2 : 1;
            else if (!strcmp(key, "waze_frame") && strlen(value) < sizeof g_waze_frame)
                snprintf(g_waze_frame, sizeof g_waze_frame, "%s", value);
            else if (!strcmp(key, "waze_record") && strlen(value) < sizeof g_waze_record)
                snprintf(g_waze_record, sizeof g_waze_record, "%s", value);
            else if (!strcmp(key, "record"))
                g_record = strcmp(value, "off") != 0;
            else if (!strcmp(key, "record_dir") && strlen(value) < sizeof g_record_dir)
                snprintf(g_record_dir, sizeof g_record_dir, "%s", value);
            else if (!strcmp(key, "waze_poll_ms"))
                g_waze_poll_ms = strtol(value, 0, 10) >= 100 ? strtol(value, 0, 10) : 500;
        }
        line = next;
    }
    if (!g_auto && pn_target_street(g_target) < 0) {
        log_line("unknown target %s, using auto", g_target);
        g_auto = 1;
    }
    snprintf(path, sizeof path, "%s/hudsend", g_dir);
    if (g_auto && g_sink[0] && access(path, 0) != 0) {    /* tests: a sink without a (fake) hudsend to ask */
        g_auto = 0;
        snprintf(g_target, sizeof g_target, "both");
    }
}

/* ---- sending ------------------------------------------------------------------------------------------------ */
/* args: the messages; host: "FBLOCK@NODE" when hudsend is to host the FBlock itself, else 0. */
static int send_to_sink(char **args, int count, const char *host)
{
    int fd = open(g_sink, O_WRONLY | O_CREAT | O_APPEND, 0644), i;
    if (fd < 0)
        return -1;
    if (host) {
        write(fd, "-H ", 3);
        write(fd, host, strlen(host));
        write(fd, " ", 1);
    }
    for (i = 0; i < count; i++) {
        write(fd, args[i], strlen(args[i]));
        write(fd, i + 1 < count ? " " : "\n", 1);
    }
    close(fd);
    return 0;
}

/* ---- child processes ---------------------------------------------------------------------------------------- *
 * The loop must never wait for a child without a limit: one that hangs in a driver would freeze the hint on the
 * displays, and not even "hints off" could take it away. */
#ifdef QNX_TARGET
#define WAIT_NOHANG QM_WNOHANG
#else
#define WAIT_NOHANG WNOHANG
#endif
#define SIGNAL_KILL 9
#define WAIT_STEP_MS 5
#define KILL_WAIT_MS 500

/* 1 when the child ended within limit_ms. */
static int ended_within(int pid, int *status, long limit_ms)
{
    long waited;
    for (waited = 0; ; waited += WAIT_STEP_MS) {
        int got = waitpid(pid, status, WAIT_NOHANG);
        if (got < 0 && status)
            *status = 127 << 8;                          /* not our child any more: nothing known of its end */
        if (got != 0)
            return 1;
        if (waited >= limit_ms)
            return 0;
        usleep(WAIT_STEP_MS * 1000);
    }
}

/* Waits limit_ms, then kills. 1: it ended by itself, 0: killed, -1: not even that ended it (stuck in a driver). */
static int wait_or_kill(int pid, int *status, long limit_ms)
{
    if (ended_within(pid, status, limit_ms))
        return 1;
    kill(pid, SIGNAL_KILL);
    return ended_within(pid, status, KILL_WAIT_MS) ? 0 : -1;
}

#define HUDSEND_LIMIT_MS 8000        /* over both timeouts: hudsend normally ends itself */
static int g_hudsend_stuck;          /* a hudsend that did not end even when killed */

static void read_answers(int fd, char *out, size_t out_size)
{
    size_t got = 0;
    ssize_t r;
    while (got + 1 < out_size && (r = read(fd, out + got, out_size - 1 - got)) > 0)
        got += (size_t)r;
    out[got] = 0;
}

/* hudsend's exit status: 0 every message answered, 1 an error answer, 2 setup failed, 3 timed out; -1 not started.
 * out (may be 0): what hudsend printed (the answers: "inst 0 fkt c04: ResultAck 00 1f ..."), at most out_size-1
 * bytes. On the host it runs <dir>/hudsend too (tests put a fake one there); without one it does not start. */
static int run_hudsend_out(char **args, int count, const char *host, const char *timeout, char *out, size_t out_size)
{
    static char program[260], name[] = "hudsend", t[] = "-t", seconds[4], n[] = "-n",
                client[] = "nbte-playnav", h[] = "-H", host_word[24], x[] = "-x", four[] = "4";
    static char env_path[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    static char env_lib[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/opt/sys/lib";
    static char env_sock[80];
    char *argv[10 + PN_MAX_ARGS], *envp[4];
    const char *sock = getenv("SOCK");
    int null_fd, pipe_fd[2] = { -1, -1 }, pid, status = 0, ended = 0, i, envc = 0, argc = 5;
    snprintf(program, sizeof program, "%s/hudsend", g_dir);
    snprintf(seconds, sizeof seconds, "%s", timeout);
    if (out && out_size)
        out[0] = 0;
    if (access(program, 0) != 0)
        return -1;
    if (g_hudsend_stuck && !ended_within(g_hudsend_stuck, &status, 0))
        return -1;
    g_hudsend_stuck = status = 0;
    argv[0] = name; argv[1] = t; argv[2] = seconds; argv[3] = n; argv[4] = client;
    if (host) {
        snprintf(host_word, sizeof host_word, "%s", host);
        argv[argc++] = h;
        argv[argc++] = host_word;
    } else if (g_tx4) {              /* the cluster took only transmission type 4 at the probe (see probe) */
        argv[argc++] = x;
        argv[argc++] = four;
    }
    for (i = 0; i < count; i++)
        argv[argc++] = args[i];
    argv[argc] = 0;
    envp[envc++] = env_path;
    envp[envc++] = env_lib;
    if (sock && strlen(sock) < sizeof env_sock - 6) {       /* the emulator's network stack is not the default one */
        snprintf(env_sock, sizeof env_sock, "SOCK=%s", sock);
        envp[envc++] = env_sock;
    }
    envp[envc] = 0;
    null_fd = open("/dev/null", O_RDWR);
    if (null_fd < 0)
        return -1;
    if (out && out_size > 1 && pipe(pipe_fd) != 0)
        pipe_fd[0] = pipe_fd[1] = -1;
#ifdef QNX_TARGET
    {
        struct qm_inheritance inherit;
        int fd_map[3];
        fd_map[0] = fd_map[2] = null_fd;
        fd_map[1] = pipe_fd[1] >= 0 ? pipe_fd[1] : null_fd;
        memset(&inherit, 0, sizeof inherit);
        pid = spawn(program, 3, fd_map, &inherit, argv, envp);
    }
#else
    pid = fork();
    if (pid == 0) {
        dup2(null_fd, 0);
        dup2(pipe_fd[1] >= 0 ? pipe_fd[1] : null_fd, 1);
        dup2(null_fd, 2);
        execve(program, argv, envp);
        _exit(127);
    }
#endif
    close(null_fd);
    if (pipe_fd[1] >= 0)
        close(pipe_fd[1]);
    if (pid > 0)
        ended = wait_or_kill(pid, &status, HUDSEND_LIMIT_MS);
    if (ended > 0 && pipe_fd[0] >= 0)        /* after its end: the few lines it prints fit into the pipe */
        read_answers(pipe_fd[0], out, out_size);
    if (pipe_fd[0] >= 0)
        close(pipe_fd[0]);
    if (pid > 0 && ended <= 0)
        log_line("hudsend %d hung, %s", pid, ended ? "not even killed: no more are started until it ends" : "killed");
    if (ended < 0)
        g_hudsend_stuck = pid;
    if (ended <= 0)
        return -1;
    return (status & 0x7F) ? -1 : ((status >> 8) & 0xFF) == 127 ? -1 : (status >> 8) & 0xFF;
}

/* The cluster leaves about one message in 500 unanswered (seen on the real 6WB firmware), and the rest of the hint is
 * then never sent: a half-drawn arrow. Drawing the same hint twice does no harm, so it goes again at once. A row of
 * many lanes for two displays is longer than one hudsend takes (exit 2, nothing sent): it goes in parts. */
static int run_hudsend(char **args, int count, const char *host)
{
#ifdef QNX_TARGET
    int code = 0;
    while (count > 0 && code == 0) {
        int part = count > HUDSEND_MESSAGES ? HUDSEND_MESSAGES : count;
        code = run_hudsend_out(args, part, host, SEND_TIMEOUT, 0, 0);
        if (code == 3)
            code = run_hudsend_out(args, part, host, SEND_TIMEOUT, 0, 0);
        args += part;
        count -= part;
    }
    return code;
#else
    (void)args;
    (void)count;
    (void)host;
    return -1;                       /* host build: displays only through the sink */
#endif
}

/* ---- target=auto: which displays answer ------------------------------------------------------------------ *
 * HUDTerminal (FBlock 0x82) instance 0 is the cluster, instance 2 the HUD. hudsend sends only when every instance
 * it is given is on the bus, so "both" on a car without 82.02 shows nothing at all: each instance is asked on its
 * own instead, with ImageGetSize (0xC04, it only reads) on the nav plane:
 *   [00 1f 01] answered (ResultAck)            the 6WB form: a 6WB cluster (on the F10 0x1F is 221 x 158)
 *   refused, [00 05] (the 6WA form) answered   a 6WA cluster (F54 and the like)
 *   both refused                               the instance is there, its handles are not (yet): the BMW navigation
 *                                              sets them up; taken as a 6WB and asked again in DETECT_AGAIN_S
 *   no answer (hudsend timed out)              no such display
 * The HUD is asked in the 6WB form only (a 6WA car is cluster-only here). 82.02 is hosted by the 6WB itself on
 * some cars, so an answer there does not prove HUD hardware: hints to a missing HUD go nowhere and cost nothing.
 * One of the two silent is not final either: a display that is still waking up does not answer, and nothing would
 * fail later to make us look again. Such a result is asked again PARTIAL_ASKS times, DETECT_AGAIN_S apart.
 * The result goes to <state>/displays (the target name) and is used from there at the next start; a send the
 * displays do not take makes PlayNav look again (at most every DETECT_AGAIN_S). */
#define DETECT_AGAIN_S g_detect_again_s
#define PARTIAL_ASKS 2
static int g_partial_asks = PARTIAL_ASKS;   /* left: every ask of a missing display holds the loop for 6 s */

/* 0 answered, 1 refused, 3 no answer, -1 hudsend did not work (2: no MOST server). */
static void hud_claim(int on);
static void set_shown(int shown);
static void set_song_shown(int shown);

static int probe(const char *message, char *answer, size_t answer_size)
{
    char word[32], *args[1];
    int code;
    snprintf(word, sizeof word, "%s", message);
    args[0] = word;
    code = run_hudsend_out(args, 1, 0, PROBE_TIMEOUT, answer, answer_size);
    if (code == 2)
        code = -1;
    /* hudsend sent the question again with transmission type 4 after a refusal with code 41 (some MINI clusters
     * take only 4): every later hudsend run gets -x 4, so it does not pay a refusal per batch. */
    if (!g_tx4 && strstr(answer, "from now on")) {
        g_tx4 = 1;
        log_line("probe %s: the display takes transmission type 4 only", message);
    }
    log_line("probe %s: %s", message, code == 0 ? "answered" : code == 1 ? "refused" : code == 3 ? "no answer"
                                                                                       : "hudsend did not work");
    return code;
}

static const char *displays_label(const char *target)
{
    return !strcmp(target, "both") ? "6WB+HUD" : !strcmp(target, "cluster") ? "6WB" : !strcmp(target, "6wa") ? "6WA"
         : !strcmp(target, "hud") ? "HUD" : "none";
}

static void use_displays(const char *target)
{
    char path[200];
    snprintf(g_target, sizeof g_target, "%s", target);
    snprintf(g_displays, sizeof g_displays, "%s", displays_label(target));
    path_in_state(path, sizeof path, "displays");
    if (target[0])
        write_whole(path, target);
    else
        unlink(path);
}

/* The displays may be gone: sent once, whatever comes back. */
static void send_to_old_target(int count)
{
    char *args[PN_MAX_ARGS];
    int i;
    for (i = 0; i < count; i++)
        args[i] = g_args[i];
    if (count > 0)
        g_sink[0] ? send_to_sink(args, count, 0) : run_hudsend(args, count, 0);
}

static void detect_displays(void)
{
    char answer[256];
    int cluster, hud, wide = 0, unsure = 0, partial;
    const char *target;
    cluster = probe("0:C04:6:001F01", answer, sizeof answer);
    if (cluster == 1) {
        if (probe("0:C04:6:0005", answer, sizeof answer) == 0)
            wide = 1;
        else
            unsure = 1;                  /* there, but without its handles yet */
        cluster = 0;
    }
    hud = wide ? 3 : probe("2:C04:6:001F01", answer, sizeof answer);
    if (hud == 1)
        hud = 0;
    if (cluster < 0 || hud < 0) {        /* hudsend did not work: nothing learned */
        snprintf(g_result, sizeof g_result, "Displays: hudsend did not run");
        g_detect_at = (long)time(0) + DETECT_AGAIN_S;
        return;
    }
    target = wide ? "6wa" : cluster == 0 && hud == 0 ? "both" : cluster == 0 ? "cluster" : hud == 0 ? "hud" : "";
    if (strcmp(target, g_target) && g_song_shown) {
        send_to_old_target(pn_song_args(g_target, 0, g_shown, g_args));
        set_song_shown(0);
        if (!g_shown)
            hud_claim(0);
    }
    if (strcmp(target, g_target) && g_shown) {
        /* the old target's hint stays where it is until it is hidden there */
        send_to_old_target(pn_hide_args(g_target, g_args));
        set_shown(0);
        hud_claim(0);
    }
    if (g_lanes_shown && strcmp(target, g_target)) {     /* the row stays on the old target until hidden there */
        send_to_old_target(pn_lane_args(g_target, 0, &g_lane_cells, g_args));
        g_lanes_shown = 0;
    }
    use_displays(target);
    partial = (!strcmp(target, "cluster") || !strcmp(target, "hud")) && g_partial_asks > 0;
    if (partial)
        g_partial_asks--;
    g_detect_at = !target[0] || unsure || partial ? (long)time(0) + DETECT_AGAIN_S : -1;
    snprintf(g_result, sizeof g_result, target[0] ? "Displays found: %s%s" : "Displays: none answered",
             g_displays, unsure ? "?" : "");
    log_line("%s", g_result);
}

/* At start: the displays found last time, else look now. */
static void start_displays(void)
{
    char path[200], text[16];
    if (!g_auto)
        return;
    path_in_state(path, sizeof path, "displays");
    if (read_small(path, text, sizeof text) > 0) {
        trim(text);
        if (pn_target_street(text) >= 0) {
            use_displays(text);
            /* "hud" alone may be left from a start when the cluster was still asleep: checked again */
            g_detect_at = !strcmp(text, "hud") ? (long)time(0) + DETECT_AGAIN_S : -1;
            log_line("displays from the last run: %s", text);
            return;
        }
    }
    g_target[0] = 0;
    g_detect_at = 0;
}

/* A send the displays did not take: look again (the car may have more or fewer displays than found). */
static void detect_after_failure(void)
{
    long soon = (long)time(0) + DETECT_AGAIN_S;
    if (g_auto && (g_detect_at < 0 || g_detect_at > soon))
        g_detect_at = soon;
}

/* 1 when the displays took the messages. */
static int send_args(int count, const char *what)
{
    char *args[PN_MAX_ARGS];
    int code, i;
    if (count < 0)                   /* target=auto and no display found: nothing to send to */
        return 0;
    for (i = 0; i < count; i++)
        args[i] = g_args[i];
    code = g_sink[0] ? send_to_sink(args, count, 0) : run_hudsend(args, count, 0);
    if (code == 0) {
        g_sent++;
        snprintf(g_result, sizeof g_result, "Display answered (%s)", what);
        return 1;
    }
    g_failed++;
    g_retry_at = (long)time(0) + RETRY_S;
    if (code < 0)
        snprintf(g_result, sizeof g_result, "hudsend did not run");
    else if (code == 3)
        snprintf(g_result, sizeof g_result, "Display: no answer");
    else
        snprintf(g_result, sizeof g_result, "Display: error (%d)", code);
    log_line("%s: %s", what, g_result);
    if (code > 0)
        detect_after_failure();
    return 0;
}

/* The same arrow, or the same roundabout exit: the picture on the display can stay. */
static int same_picture(const struct pn_hint *a, const struct pn_hint *b)
{
    if (a->camera || b->camera)
        return a->camera == b->camera;
    return a->arrow == b->arrow && a->exit == b->exit && (!a->exit || a->exit_angle == b->exit_angle);
}

static int same_hint(const struct pn_hint *a, const struct pn_hint *b)
{
    return same_picture(a, b) && !strcmp(a->distance, b->distance) && !strcmp(a->unit, b->unit) &&
           (!pn_street || pn_target_street(g_target) <= 0 || !strcmp(a->road, b->road));
}

/* Brings the displays to the wanted hint (0 = none); a failed send is tried again after RETRY_S. */
/* The HUD tachometer (apps/hudtach) draws in the same nav area and gives way while the state file "hud" exists:
 * set before the first hint goes out, removed after the hint is hidden. "share" (the 6WB HUD, our digits off): the
 * tachometer may keep a thin rpm strip at the top of the picture; "full": it leaves the HUD to us. The tachometer
 * answers with its state file "yielded" (the rows it kept) once its last frame has reached the HUD; we wait for that
 * (2 s at most) instead of a fixed pause. The 6WA (one picture for
 * arrow and bar) gets "full"; the 6WB cluster alone leaves the tachometer alone. */
static void hud_claim(int on)
{
    char path[200], text[16];
    int fd, i, share;
    path_in_state(path, sizeof path, "hud");
    if (!on) {
        unlink(path);
        pn_hud_top = 0;
        return;
    }
    /* the 6WA: the tachometer draws its bar and digits in the same picture as our arrow, so it steps aside too */
    if (strcmp(g_target, "both") && strcmp(g_target, "hud") && strcmp(g_target, "6wa"))
        return;
    share = !pn_layout.digits && strcmp(g_target, "6wa");
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (write(fd, share ? "share\n" : "full\n", share ? 6 : 5) < 0)
            log_line("hud claim: not written");
        close(fd);
    }
    pn_hud_top = 0;
    snprintf(path, sizeof path, "%s/hudtach.pid", g_hudtach);
    if (access(path, 0) != 0)
        return;
    snprintf(path, sizeof path, "%s/yielded", g_hudtach);
    for (i = 0; i < 20; i++) {
        if (read_small(path, text, sizeof text) > 0) {
            pn_hud_top = share ? (int)strtol(text, 0, 10) : 0;
            if (pn_hud_top < 0 || pn_hud_top > 40)
                pn_hud_top = 0;
            return;
        }
        usleep(100000);
    }
    log_line("hud claim: no answer from the tachometer");
}

/* layout.conf (written by the settings screen): read again when its text changed; a hint on the displays is
 * then drawn again in the new place. No stat() in the QNX shim, so the text is compared. */
static void reload_layout(void)
{
    char text[512];
    if (read_small(g_layout_path, text, sizeof text) < 0)
        text[0] = 0;
    if (!strcmp(text, g_layout_text))
        return;
    snprintf(g_layout_text, sizeof g_layout_text, "%s", text);
    pn_layout_parse(&pn_layout, text);
    g_redraw = 1;
    log_line("layout: arrow %d,%d size %d digits %s at %d,%d size %d", pn_layout.arrow_x, pn_layout.arrow_y,
             pn_layout.arrow_size, pn_layout.digits ? "on" : "off", pn_layout.digits_x, pn_layout.digits_y,
             pn_layout.digits_size);
}

/* The settings screen writes state "preview" = a unix time: until then a sample hint shows where the owner put it,
 * with or without a phone, so the sliders can be tried on the HUD. */
static int preview_on(void)
{
    char path[200], text[32];
    path_in_state(path, sizeof path, "preview");
    if (read_small(path, text, sizeof text) <= 0)
        return 0;
    return strtol(text, 0, 10) > (long)time(0);
}

/* 1 while a failed send still waits for its next try. The head unit's clock may be set back at any time: a wait
 * longer than RETRY_S is such a jump and does not count. */
static int waits_for(long retry_at)
{
    long left = retry_at - (long)time(0);
    return left > 0 && left <= RETRY_S;
}

/* The state file "shown": a hint is on the displays. A daemon that finds it at its start has to hide that hint. */
static void set_shown(int shown)
{
    char path[200];
    if (g_shown == shown)
        return;
    g_shown = shown;
    path_in_state(path, sizeof path, "shown");
    if (shown)
        write_whole(path, "1\n");
    else
        unlink(path);
}

static void show(const struct pn_hint *wanted)
{
    if (waits_for(g_retry_at))
        return;
    if (!wanted) {
        if (g_shown && send_args(pn_hide_args(g_target, g_args), "hide")) {
            set_shown(0);
            hud_claim(0);
        }
        return;
    }
    if (g_redraw && g_shown)
        g_shown_hint.arrow = -1;     /* not the same arrow: drawn whole in the new place */
    g_redraw = 0;
    if (g_shown && same_hint(wanted, &g_shown_hint))
        return;
    if (!g_shown)
        hud_claim(1);
    /* The arrow on the display stays; only the texts change. */
    if (g_shown && same_picture(wanted, &g_shown_hint)) {
        if (!send_args(pn_show_args(g_target, wanted, 1, g_args), "distance"))
            return;
    } else if (!send_args(pn_show_args(g_target, wanted, 0, g_args), "arrow")) {
        if (!g_shown)
            hud_claim(0);
        return;
    }
    set_shown(1);
    g_shown_hint = *wanted;
}

/* The state file "shown" says "song" while only the track is up: a daemon that starts after a crash clears both. */
static void set_song_shown(int shown)
{
    char path[200];
    g_song_shown = shown;
    if (g_shown)
        return;                      /* the file is the hint's */
    path_in_state(path, sizeof path, "shown");
    if (shown)
        write_whole(path, "song\n");
    else
        unlink(path);
}

/* Brings the HUD's street line to `text` (0 = none), next to the arrow or alone. */
static void show_song_text(const char *text)
{
    int count;
    if (waits_for(g_retry_at))
        return;
    if (text ? g_song_shown && !strcmp(text, g_song_text) : !g_song_shown)
        return;
    count = pn_song_args(g_target, text, g_shown, g_args);
    if (count <= 0) {                /* no 6WB HUD */
        g_song_shown = 0;
        return;
    }
    if (text && !g_song_shown && !g_shown) {
        hud_claim(1);
        count = pn_song_args(g_target, text, 0, g_args);     /* the tachometer may have kept its rows */
    }
    if (!send_args(count, text ? "track" : "track hide")) {
        if (!g_song_shown && !g_shown)
            hud_claim(0);
        return;
    }
    snprintf(g_song_text, sizeof g_song_text, "%s", text ? text : "");
    set_song_shown(text != 0);
    if (!text && !g_shown)
        hud_claim(0);
}

/* A new title goes on the HUD for song_s seconds (the artist may come a moment later). `track` 0: no track, or not
 * now (switched off, the BMW navigation guides). With street=on the line belongs to the hint while one is shown. */
static void show_song(const struct pn_track *track, int with_hint)
{
    static char title[PN_TITLE_BYTES];
    static long since = -1;
    char text[PN_SONG_BYTES];
    long elapsed;
    if (!track) {
        show_song_text(0);
        return;
    }
    if (strcmp(title, track->title)) {
        snprintf(title, sizeof title, "%s", track->title);
        since = (long)time(0);
    }
    elapsed = (long)time(0) - since;
    if (with_hint && pn_street) {        /* the arrow brought its street into the line */
        since = -1;
        g_song_shown = 0;
        return;
    }
    if (since < 0 || elapsed < 0 || elapsed >= g_song_s) {
        since = -1;
        show_song_text(0);
        return;
    }
    pn_song_text(track, elapsed, g_song_s, text, sizeof text);
    show_song_text(text);
}

/* Brings the cluster's media list to the wanted track (0 = none); a failed send is tried again after RETRY_S. */
static void show_track(const struct pn_track *wanted)
{
    char *args[PN_LIST_ARGS];
    int code, i;
    if (waits_for(g_media_retry_at))
        return;
    if (wanted ? g_track_shown && !memcmp(wanted, &g_shown_track, sizeof *wanted) : !g_track_shown)
        return;
    pn_track_args(wanted, g_list_args);
    for (i = 0; i < PN_LIST_ARGS; i++)
        args[i] = g_list_args[i];
    code = g_sink[0] ? send_to_sink(args, PN_LIST_ARGS, PN_LIST_HOST) : run_hudsend(args, PN_LIST_ARGS, PN_LIST_HOST);
    if (code != 0) {
        g_media_retry_at = (long)time(0) + RETRY_S;
        if (code != g_media_error)       /* tried again every few seconds: one line for each kind of failure */
            log_line("media list: hudsend %s (%d)", code < 0 ? "did not run" : "failed", code);
        g_media_error = code;
        return;
    }
    if (g_media_error || !wanted != !g_track_shown)
        log_line("media list: %s", wanted ? "sent" : "cleared");
    g_media_error = 0;
    g_track_shown = wanted != 0;
    if (wanted)
        g_shown_track = *wanted;
}

/* Brings the lane strip to the wanted row (0 = none). */
static void show_lanes(const struct pn_lane_set *wanted)
{
    struct pn_lane_cells cells;
    int count;
    if (waits_for(g_retry_at))
        return;
    if (wanted ? g_lanes_shown && !memcmp(wanted, &g_shown_lanes, sizeof *wanted) : !g_lanes_shown)
        return;
    cells = g_lane_cells;
    count = pn_lane_args(g_target, wanted, &cells, g_args);
    if (count > 0 && !send_args(count, wanted ? "lanes" : "lanes hide"))
        return;
    g_lane_cells = cells;
    g_lanes_shown = wanted != 0;
    if (wanted)
        g_shown_lanes = *wanted;
}

/* 1 when this process id runs a program of that name, and not from the folder `skip` */
static int process_is(const char *pid, const char *name, const char *skip)
{
    char path[260], exe[260];
    const char *base;
    snprintf(path, sizeof path, "%s/%s/exefile", g_proc, pid);
    if (read_small(path, exe, sizeof exe) <= 0)
        return 0;
    trim(exe);
    base = strrchr(exe, '/');
    return !strcmp(base ? base + 1 : exe, name) && !(skip && !strncmp(exe, skip, strlen(skip)));
}

/* 1 when a process whose program is named `name` runs: <proc>/<pid>/exefile holds its path. A process whose path
 * starts with `skip` does not count (0: every one counts).
 * pid_out (16 bytes, may be 0): the process id found. */
static int process_runs_except(const char *name, const char *skip, char *pid_out)
{
    void *entry;
    DIR *dir = opendir(g_proc);
    int found = 0;
    if (!dir)
        return 0;
    while (!found && (entry = readdir(dir)) != 0) {
        const char *pid = qm_dirent_name(entry);
        if (pid[0] < '0' || pid[0] > '9')
            continue;
        found = process_is(pid, name, skip);
        if (found && pid_out)
            snprintf(pid_out, 16, "%s", pid);
    }
    closedir(dir);
    return found;
}

/* The iAP2 process: the one found last time is asked alone, all are looked through only when it is gone. */
static int session_runs(void)
{
    static char pid[16];
    static long searched;
    long now = (long)time(0);
    if (pid[0] && process_is(pid, g_session_process, 0))
        return 1;
    if (!pid[0] && searched && now >= searched && now - searched < PROCESS_SEARCH_S)
        return 0;
    pid[0] = 0;
    searched = now;
    return process_runs_except(g_session_process, 0, pid);
}

/* 1 while the hook went in after the iAP2 process had started without it: hints start from its next start (the
 * phone reconnected). Cleared when that process ends. */
static int g_hook_waiting;
static int unhooked_session_runs(void);

/* carplay.txt in the state dir: "on" while the iAP2 process runs (a CarPlay session), else "off"; read by Deck,
 * whose Navigation card variant "CarPlay" shows the CarPlay card only then. Written on a change. */
static void write_carplay(int alive)
{
    static int last = -1;
    char path[200];
    if (alive == last)
        return;
    last = alive;
    path_in_state(path, sizeof path, "carplay.txt");
    write_whole(path, alive ? "on\n" : "off\n");
}

/* The CarPlay session ended when the iAP2 process that was running is gone: forget the route and the track. */
static void watch_session(void)
{
    long now = (long)time(0);
    int alive;
    if (!g_session_process[0] || now - g_process_checked < PROCESS_CHECK_S)
        return;
    g_process_checked = now;
    alive = session_runs();
    if (g_session_alive && !alive) {
        log_line("%s ended: route forgotten", g_session_process);
        pn_session_init(&g_session);
    }
    if (g_hook_waiting && !unhooked_session_runs()) {
        g_hook_waiting = 0;
        log_line("%s without the hook ended: the hook applies from now on", g_session_process);
    }
    g_session_alive = alive;
    write_carplay(alive);
}

static const char *route_note(int route_state)
{
    switch (route_state) {
    case PN_NO_ROUTE_SET: return "no route";
    case PN_ARRIVED: return "arrived";
    case PN_LOADING: return "loading route";
    case PN_LOCATING: return "locating";
    case PN_REROUTING: return "rerouting";
    case PN_PROCEED_TO_ROUTE: return "back to route";
    }
    return "";
}

/* The hint to show now: the phone's, or the last one kept through a gap (grace_s) or while the next maneuver is
 * not described yet (wait_s); 0 = hide. *note says why a hint is kept or hidden. */
static const struct pn_hint *wanted_hint(const struct pn_hint *hint, int have, const char **note)
{
    long now = (long)time(0), limit;
    int why = pn_why(&g_session);
    *note = route_note(g_session.route_state);
    if (have && why != PN_WHY_ARRIVED) {
        g_lost_at = -1;
        return hint;
    }
    if (!g_shown || (why != PN_WHY_GAP && why != PN_WHY_WAITING))
        return 0;
    if (g_lost_at < 0)
        g_lost_at = now;
    limit = why == PN_WHY_WAITING ? g_wait_s : g_grace_s;
    if (why == PN_WHY_WAITING)
        *note = "next maneuver";
    return now - g_lost_at < limit ? &g_shown_hint : 0;
}

/* ---- stream and screen -------------------------------------------------------------------------------------- */
/* The whole-file write lock around emptying the stream: 1 = go on (locked), 0 = the writer holds it, try at the
 * next poll. QNX /dev/shmem has no file locks (qnxmini.h has no F_SETLK): there the daemon never cuts the file, a
 * packet appended between its last read and the cut would be lost. The writer starts the file over instead
 * (libpnhook.so past 1 MB) and the daemon follows (size < offset). lock = 0 lets go. */
static int stream_lock(int fd, int lock)
{
#ifdef F_SETLK
    struct flock range;
    memset(&range, 0, sizeof range);
    range.l_type = lock ? F_WRLCK : F_UNLCK;
    range.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &range) == 0 || !lock)
        return 1;
    return errno != EAGAIN && errno != EACCES;
#else
    (void)fd;
    return !lock;
#endif
}

static void read_stream(void)
{
    unsigned char data[2048];
    char path[200];
    long size;
    int fd, got, any = 0;
    path_in_state(path, sizeof path, "stream");
    fd = open(path, O_RDWR);
    if (fd < 0)
        return;
    size = (long)lseek(fd, 0, SEEK_END);
    if (size < g_stream_offset)
        g_stream_offset = 0;                             /* the writer started the file over */
    lseek(fd, (off_t)g_stream_offset, SEEK_SET);
    while ((got = (int)read(fd, data, sizeof data)) > 0) {
        pn_feed(&g_session, data, got);
        g_stream_offset += got;
        any = 1;
    }
    if (g_stream_offset > STREAM_LIMIT && stream_lock(fd, 1)) {
        while ((got = (int)read(fd, data, sizeof data)) > 0) {   /* what came in since: before the cut */
            pn_feed(&g_session, data, got);
            g_stream_offset += got;
            any = 1;
        }
        if ((long)lseek(fd, 0, SEEK_END) == g_stream_offset && ftruncate(fd, 0) == 0)
            g_stream_offset = 0;
        stream_lock(fd, 0);
    }
    if (any)
        g_last_bytes = (long)time(0);
    if (g_session.guidance_messages != g_guidance_seen) {
        g_guidance_seen = g_session.guidance_messages;
        g_last_guidance = (long)time(0);
    }
    close(fd);
}

/* At start: skip what an earlier session left in the stream, when there is a process to tell (session_process set
 * and not running). With it running, or nothing to watch, read from the start: the route may be in it. */
static void skip_old_stream(void)
{
    char path[200];
    int fd;
    if (!g_session_process[0] || process_runs_except(g_session_process, 0, 0))
        return;
    path_in_state(path, sizeof path, "stream");
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return;
    g_stream_offset = (long)lseek(fd, 0, SEEK_END);
    close(fd);
    if (g_stream_offset > 0)
        log_line("old stream skipped (%ld bytes, %s not running)", g_stream_offset, g_session_process);
}

static int hook_is_on(void);

/* tile.txt: the main-menu tile's picture and line (pn_tile), read by the plugin; written only on a change. */
static void write_tile(const struct pn_hint *hint)
{
    static char last[PN_TILE_BYTES];
    char text[PN_TILE_BYTES], path[200];
    pn_tile(hint, text, sizeof text);
    if (!strcmp(text, last))
        return;
    snprintf(last, sizeof last, "%s", text);
    path_in_state(path, sizeof path, "tile.txt");
    write_whole(path, text);
}

/* Home's line (nbte_tileinfo.h): the hint while there is one, written again before it expires; gone without one */
static void write_tile_info(const struct pn_hint *hint)
{
    static char last[NBTE_TILE_INFO_TEXT];
    static long written;
    char text[NBTE_TILE_INFO_TEXT];
    long now = (long)time(0);
    pn_tile_info(hint, text, sizeof text);
    if (!strcmp(text, last) && (!text[0] || now - written < 20))
        return;
    snprintf(last, sizeof last, "%s", text);
    written = now;
    if (text[0])
        nbte_tile_info_write("PlayNav", text, 60);
    else
        nbte_tile_info_clear("PlayNav");
}

static void write_screen(const struct pn_hint *hint, const struct pn_track *track, int enabled, int media,
                         const struct pn_lane_set *lanes, const char *note)
{
    char text[PN_SCREEN_BYTES], path[200];
    struct pn_view view;
    if (state_has("hold")) {
        g_last_screen[0] = 0;                            /* write again once the hold is gone */
        return;
    }
    view.enabled = enabled;
    view.target = g_auto ? g_displays : g_target;
    view.hint = hint;
    view.shown = g_shown;
    view.age_s = g_last_bytes < 0 ? -1 : (long)time(0) - g_last_bytes;
    view.guidance_messages = g_session.guidance_messages;
    view.sent = g_sent;
    view.failed = g_failed;
    view.last_result = g_result;
    view.media = media;
    view.track = track;
    view.playing_messages = g_session.playing_messages;
    view.media_error = g_media_error;
    view.lanes = lanes;
    view.lanes_on = state_has("lanes");
    view.song_on = state_has("song");
    view.note = note;
    view.hook = hook_is_on();
    view.reconnect = g_hook_waiting;
    write_tile(hint);
    write_tile_info(hint);
    pn_screen(&view, text, sizeof text);
    if (!strcmp(text, g_last_screen))
        return;
    snprintf(g_last_screen, sizeof g_last_screen, "%s", text);
    path_in_state(path, sizeof path, "screen.txt");
    write_whole(path, text);
}

/* ---- the iAP2 hook ------------------------------------------------------------------------------------------- */
#ifdef QNX_TARGET
int pathmgr_symlink(const char *path, const char *symlink);     /* ln -sP: lives in the path manager, not on disk */
int pathmgr_unlink(const char *path);
int chmod(const char *path, mode_t mode);
#endif

static void hook_paths(char *wrapper, char *copy, char *library, size_t capacity)
{
    const char *name = strrchr(g_hook_binary, '/');
    name = name ? name + 1 : g_hook_binary;
    snprintf(wrapper, capacity, "%s/hook/%s.sh", g_state, name);
    snprintf(copy, capacity, "%s/hook/%s", g_state, name);      /* the same name: other processes look it up */
    snprintf(library, capacity, "%s/libpnhook.so", g_dir);
}

/* 1 when our wrapper is in place (from the next start of mm-ipod on). */
static int hook_is_on(void)
{
    char wrapper[260], copy[260], library[260];
    hook_paths(wrapper, copy, library, sizeof wrapper);
    return access(wrapper, 0) == 0;
}

/* 1 when the iAP2 program runs from somewhere else than our copy: it started without the hook. */
static int unhooked_session_runs(void)
{
    char wrapper[260], copy[260], library[260], *slash;
    const char *name = strrchr(g_hook_binary, '/');
    hook_paths(wrapper, copy, library, sizeof wrapper);
    slash = strrchr(copy, '/');
    if (slash)
        slash[1] = 0;                                     /* "<state>/hook/" */
    return process_runs_except(name ? name + 1 : g_hook_binary, copy, 0);
}

/* 1 when the file at the binary's path is a script: ours, or somebody else's wrapper. */
static int hook_binary_is_script(void)
{
    char start[4];
    int fd = open(g_hook_binary, O_RDONLY), got;
    if (fd < 0)
        return 0;
    got = (int)read(fd, start, 2);
    close(fd);
    return got == 2 && start[0] == '#' && start[1] == '!';
}

static long file_size(const char *path)
{
    int fd = open(path, O_RDONLY);
    long size;
    if (fd < 0)
        return -1;
    size = (long)lseek(fd, 0, SEEK_END);
    close(fd);
    return size;
}

static int copy_file(const char *from, const char *to)
{
    char data[4096];
    int in = open(from, O_RDONLY), out, got = 0, good = 0;
    if (in < 0)
        return -1;
    out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out >= 0) {
        while ((got = (int)read(in, data, sizeof data)) > 0) {
            if (write(out, data, (size_t)got) != got)
                break;
            good = 1;
        }
        close(out);
    }
    close(in);
    if (out < 0 || got != 0 || !good) {
        unlink(to);
        return -1;
    }
    chmod(to, 0755);
    return 0;
}

/* 0 when the hook is in place (or was); the outcome in words either way. */
static int hook_on(char *message, size_t capacity)
{
    char wrapper[260], copy[260], library[260], folder[200], script[1200];
    int n;
    hook_paths(wrapper, copy, library, sizeof wrapper);
    if (access(library, 0) != 0) {
        snprintf(message, capacity, "hook: no %s", library);
        return 1;
    }
    if (hook_binary_is_script()) {
        if (access(wrapper, 0) == 0) {
            snprintf(message, capacity, "hook: already on");
            return 0;
        }
        snprintf(message, capacity, "hook: %s is somebody else's script, left alone", g_hook_binary);
        return 1;
    }
    mkdir(g_state, 0775);
    path_in_state(folder, sizeof folder, "hook");
    mkdir(folder, 0775);
    /* A copy from an earlier hook-on is kept: an mm-ipod may be running from it. */
    if ((file_size(copy) <= 0 || file_size(copy) != file_size(g_hook_binary)) && copy_file(g_hook_binary, copy) != 0) {
        snprintf(message, capacity, "hook: cannot copy %s", g_hook_binary);
        return 1;
    }
    /* Should the copy be gone, the script runs the binary from the disk itself (/fs/sda0, past the link). */
    n = snprintf(script, sizeof script,
                 "#!/bin/ksh\n# PlayNav: %s with libpnhook.so (route guidance for the instrument cluster)\n"
                 "L=%s\nB=%s\n[ -x $B ] || B=/fs/sda0%s\n"
                 "[ -f $L ] && export LD_PRELOAD=$L${LD_PRELOAD:+:$LD_PRELOAD}\n"
                 "export PNHOOK_STREAM=%s/stream PNHOOK_LOG=%s/hook.log\nexec $B \"$@\"\n",
                 g_hook_binary, library, copy, g_hook_binary, g_state, g_state);
    if (n < 0 || n >= (int)sizeof script) {
        snprintf(message, capacity, "hook: paths too long");
        return 1;
    }
    write_whole(wrapper, script);
    chmod(wrapper, 0755);
#ifdef QNX_TARGET
    if (pathmgr_symlink(wrapper, g_hook_binary) != 0 || !hook_binary_is_script()) {
        pathmgr_unlink(g_hook_binary);
        unlink(wrapper);
        snprintf(message, capacity, "hook: the path manager did not take the link");
        return 1;
    }
    snprintf(message, capacity, "hook: on from the next CarPlay connection");
#else
    snprintf(message, capacity, "hook: wrapper written (the link exists only on QNX)");
#endif
    return 0;
}

static int hook_off(char *message, size_t capacity)
{
    char wrapper[260], copy[260], library[260];
    hook_paths(wrapper, copy, library, sizeof wrapper);
    if (access(wrapper, 0) != 0) {
        snprintf(message, capacity, "hook: was not on");
        return 0;
    }
#ifdef QNX_TARGET
    pathmgr_unlink(g_hook_binary);
#endif
    unlink(wrapper);                 /* the copy stays: an mm-ipod started through the wrapper may still run from it */
    snprintf(message, capacity, "hook: off from the next CarPlay connection");
    return 0;
}

static int cmd_hook(const char *command)
{
    char message[300];
    int code;
    load_config();
    if (!strcmp(command, "hook-on")) {
        code = hook_on(message, sizeof message);
    } else if (!strcmp(command, "hook-off")) {
        code = hook_off(message, sizeof message);
    } else {
        code = hook_is_on() ? 0 : 1;
        snprintf(message, sizeof message, "hook: %s", code ? "off" : "on");
    }
    printf("%s\n", message);
    return code;
}

/* ---- commands ----------------------------------------------------------------------------------------------- */
static int running_pid(void)
{
    char path[200], text[32];
    int pid;
    path_in_state(path, sizeof path, "playnav.pid");
    if (read_small(path, text, sizeof text) <= 0)
        return 0;
    pid = (int)strtol(text, 0, 10);
    return pid > 0 && kill(pid, 0) == 0 ? pid : 0;
}

static int cmd_stop(void)
{
    char path[200];
    int pid = running_pid(), i;
    if (!pid) {
        printf("not running\n");
        return 0;
    }
    kill(pid, SIGNAL_TERMINATE);
    for (i = 0; i < 100 && kill(pid, 0) == 0; i++)       /* it hides the hint first: up to hudsend's timeout */
        usleep(100000);
    path_in_state(path, sizeof path, "playnav.pid");
    unlink(path);
    printf("stopped %d\n", pid);
    return 0;
}

static int cmd_status(void)
{
    char path[200], text[PN_SCREEN_BYTES];
    int running = running_pid() != 0;
    path_in_state(path, sizeof path, "screen.txt");
    if (read_small(path, text, sizeof text) < 0)
        snprintf(text, sizeof text, "never started\n");
    printf("%s%s", running ? "" : "(not running)\n", text);
    return running ? 0 : 1;
}

static void on_terminate(int signal_number)
{
    (void)signal_number;
    g_stop = 1;
}

/* ---- Waze: the turn card on the CarPlay picture -------------------------------------------------------------
 * Waze tells the head unit it sends no turn-by-turn data; it draws its card on the CarPlay screen instead. A child
 * (playnav-qnx waze) grabs the screen, reads the card (pn_waze.c) and writes <state>/waze every poll:
 *   "TIME hint ARROW EXIT ANGLE DISTANCE UNIT\nROAD\n", "TIME off-route\n" or "TIME -\n" (TIME: seconds).
 * A child of its own because a libscreen call that hangs ends the process (pn_screen.h). It ends itself when the
 * daemon that started it is gone. */
#define WAZE_FRESH_S 3
#define WAZE_STUCK_S 15               /* without a reading: over the watchdog of one screen call */
#define WAZE_STOP_S 2                 /* from the request to end to the kill */
static long g_waze_alive_at, g_waze_stop_at;

static int cmd_waze(void)
{
    struct pn_waze_tracker tracker;
    struct pn_waze_alert_hold alert_hold;
    struct pn_waze_alert alert;
    struct pn_waze_card card;
    struct pn_frame frame;
    struct pn_hint hint;
    char path[200], text[400], why[160], last[64] = "", reading[64];
    long now_ms = 0;
    int parent, saved = 0, active, failures = 0;
    load_config();
    parent = running_pid();
    if (!g_waze_frame[0] && pn_screen_open(why, sizeof why) != 0) {
        log_line("waze: no screen capture: %s", why);
        return 1;
    }
    log_line("waze: reading %s every %ld ms", g_waze_frame[0] ? g_waze_frame : "the screen", g_waze_poll_ms);
    pn_waze_tracker_init(&tracker);
    memset(&alert_hold, 0, sizeof alert_hold);
    path_in_state(path, sizeof path, "waze");
    signal(SIGNAL_TERMINATE, on_terminate);
    while (!g_stop && (!parent || kill(parent, 0) == 0)) {
        int got = g_waze_frame[0] ? pn_ppm_load(g_waze_frame, &frame) : pn_screen_grab(&frame);
        struct pn_hint camera;
        memset(&card, 0, sizeof card);
        memset(&alert, 0, sizeof alert);
        if (got == 0) {
            pn_waze_read(&frame, &card);
            pn_waze_alert_read(&frame, &alert);
        } else if (++failures % 20 == 1)
            log_line("waze: no frame (%d)", failures);
        active = pn_waze_track(&tracker, &card, now_ms, &hint);
        if (pn_waze_camera(&alert_hold, &alert, now_ms, active ? &hint : 0, &camera))
            snprintf(text, sizeof text, "%ld camera %s %s\n\n", (long)time(0), camera.distance, camera.unit);
        else if (active)
            snprintf(text, sizeof text, "%ld hint %d %d %d %s %s\n%s\n", (long)time(0), hint.arrow, hint.exit,
                     hint.exit_angle, hint.distance[0] ? hint.distance : "0", hint.unit ? hint.unit : "m", hint.road);
        else
            snprintf(text, sizeof text, "%ld %s\n", (long)time(0), tracker.off_route ? "off-route" : "-");
        write_whole(path, text);
        snprintf(reading, sizeof reading, "%d %d %d %d %s %d", card.found, card.off_route, card.arrow, card.exit,
                 card.distance, alert.found);
        if (g_waze_record[0] && got == 0 && saved < 300 && strcmp(reading, last)) {
            char name[260];
            snprintf(name, sizeof name, "%s/waze-%03d.ppm", g_waze_record, saved++);
            pn_ppm_save(name, &frame, 0, 0, frame.width, frame.height);
        }
        snprintf(last, sizeof last, "%s", reading);
        usleep((unsigned)(g_waze_poll_ms * 1000));
        now_ms += g_waze_poll_ms;
    }
    unlink(path);
    return 0;
}

/* Starts "playnav-qnx WORD --state STATE --dir DIR" detached, its output to /dev/null: the pid, or 0. */
static int spawn_self(char *word)
{
    static char name[] = "playnav-qnx", state[] = "--state", dir[] = "--dir";
    char *argv[7], *envp[1] = { 0 };
    int pid, null_fd = open("/dev/null", O_RDWR);
    argv[0] = name; argv[1] = word; argv[2] = state; argv[3] = g_state; argv[4] = dir; argv[5] = g_dir;
    argv[6] = 0;
    if (null_fd < 0)
        return 0;
#ifdef QNX_TARGET
    {
        struct qm_inheritance inherit;
        int fd_map[3] = { null_fd, null_fd, null_fd };
        memset(&inherit, 0, sizeof inherit);
        pid = spawn(g_self, 3, fd_map, &inherit, argv, envp);
    }
#else
    pid = fork();
    if (pid == 0) {
        dup2(null_fd, 0); dup2(null_fd, 1); dup2(null_fd, 2);
        execve(g_self, argv, envp);
        _exit(127);
    }
#endif
    close(null_fd);
    return pid < 0 ? 0 : pid;
}

/* Asks the reader to end, then kills it; never waits for it (see ended_within): waze_child collects it later. */
static void waze_stop(const char *why)
{
    long now = (long)time(0);
    if (!g_waze_stop_at) {
        g_waze_stop_at = now;
        log_line("waze: reader %d stops: %s", g_waze_pid, why);
        kill(g_waze_pid, SIGNAL_TERMINATE);
    } else if (now - g_waze_stop_at >= WAZE_STOP_S || now < g_waze_stop_at) {
        kill(g_waze_pid, SIGNAL_KILL);
    }
}

/* Starts and stops the reader. 1 while it runs and is wanted: then its picture is the source of the hint. */
static int waze_child(int wanted)
{
    static char word[] = "waze";
    static time_t retry_at;
    if (g_waze_pid && ended_within(g_waze_pid, 0, 0)) {
        char path[200];
        log_line("waze: reader %d ended", g_waze_pid);
        path_in_state(path, sizeof path, "waze");
        unlink(path);                            /* a killed one leaves its last reading */
        g_waze_pid = 0;
        g_waze_stop_at = 0;
    }
    if (g_waze_pid) {
        if (g_waze_stop_at || !wanted)
            waze_stop("not needed");
        else if ((long)time(0) - g_waze_alive_at > WAZE_STUCK_S)
            waze_stop("no reading");             /* hangs in a screen call: a new one takes its place */
    } else if (wanted && (time(0) >= retry_at || retry_at - time(0) > 30)) {
        g_waze_pid = spawn_self(word);
        g_waze_alive_at = (long)time(0);
        if (g_waze_pid)
            log_line("waze: reader %d started", g_waze_pid);
        else {                                   /* not every turn of the loop: that is a busy head unit */
            log_line("waze: reader did not start (%s), again in 30 s", g_self);
            retry_at = time(0) + 30;
        }
    }
    return wanted && g_waze_pid;
}

/* ---- the record of maneuvers without an arrow of their own ---------------------------------------------------- */

/* Recording needs Diag next to PlayNav. Diag is an admin-only tool for debugging and tuning: only the nbte.online
 * admin installs it (audience=admin, never shown in the catalog), and having it on the car is the owner's consent
 * that this car's logs, this record and its frames go to the admin page. Without Diag nothing is recorded. */
static int record_allowed(void)
{
    char path[260];
    snprintf(path, sizeof path, "%s/../Diag/nbtapp.ini", g_dir);
    return g_record && access(path, 0) == 0;
}

static int record_seen(int type)
{
    int i;
    for (i = 0; i < g_recorded_count; i++)
        if (g_recorded[i] == type)
            return 1;
    if (g_recorded_count < RECORD_TYPES)
        g_recorded[g_recorded_count++] = type;
    return 0;
}

/* The phone names a maneuver we draw only a stand-in arrow for (an off-ramp, keep left, arrival): note it once per
 * type in maneuvers.log, without road names, and have a frame of the CarPlay screen saved next to the state. */
static void record_unknown(const struct pn_hint *hint)
{
    char line[300], about[200], lanes_text[64] = "-", path[260];
    struct pn_lane_set lanes;
    int type, fd;
    if (g_grab_pid && waitpid(g_grab_pid, 0, WAIT_NOHANG) == g_grab_pid)
        g_grab_pid = 0;
    if (!pn_unknown_maneuver(&g_session, &type, about, sizeof about) || record_seen(type) || !record_allowed())
        return;
    if (pn_lanes(&g_session, &lanes))
        pn_lane_text(&lanes, lanes_text, sizeof lanes_text);
    mkdir(g_record_dir, 0755);
    snprintf(path, sizeof path, "%s/maneuvers.log", g_record_dir);
    snprintf(line, sizeof line, "%ld %s drawn=%s distance=%s%s lanes=%s source=%s\n", (long)time(0), about,
             pn_arrow_text(hint->arrow), hint->distance, hint->unit ? hint->unit : "",
             lanes_text, g_session.source_name[0] ? g_session.source_name : "-");
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0 && lseek(fd, 0, SEEK_END) < RECORD_LIMIT)
        write(fd, line, strlen(line));
    if (fd >= 0)
        close(fd);
    if (!g_grab_pid) {
        static char word[] = "grab";
        g_grab_pid = spawn_self(word);
    }
    log_line("record: maneuver type %d without its own arrow", type);
}

/* playnav-qnx grab: one frame of the screen (or waze_frame=) into the first free unknown-N.txt of the state dir. */
static int cmd_grab(void)
{
    struct pn_frame frame;
    char path[260], why[160];
    int slot;
    load_config();
    for (slot = 1; slot <= RECORD_FRAMES; slot++) {
        snprintf(path, sizeof path, "%s/unknown-%d.txt", g_state, slot);
        if (access(path, 0) != 0)
            break;
    }
    if (slot > RECORD_FRAMES)
        return 0;
    if (g_waze_frame[0] ? pn_ppm_load(g_waze_frame, &frame) != 0
                        : pn_screen_open(why, sizeof why) != 0 || pn_screen_grab(&frame) != 0) {
        log_line("grab: no frame");
        return 1;
    }
    if (pn_ppm_save_text(path, &frame, FRAME_SHRINK) != 0) {
        log_line("grab: %s not written", path);
        return 1;
    }
    log_line("grab: unknown-%d.txt", slot);
    return 0;
}

/* The child's reading: 1 and the hint, 0 none (note says why), -1 nothing fresh from the child. */
static int waze_hint(struct pn_hint *hint, const char **note)
{
    static const char *const units[] = { "km", "mi", "ft", "yd", "m" };
    char path[200], text[400], *at, *end;
    long age;
    size_t n;
    int i;
    path_in_state(path, sizeof path, "waze");
    if (read_small(path, text, sizeof text) <= 0)
        return -1;
    age = (long)time(0) - strtol(text, &at, 10);
    if (at == text || age > WAZE_FRESH_S || age < -WAZE_FRESH_S)
        return -1;
    if (!strncmp(at, " off-route", 10)) {
        *note = "Waze: back to route";
        return 0;
    }
    memset(hint, 0, sizeof *hint);
    if (!strncmp(at, " camera ", 8)) {   /* "camera DISTANCE UNIT": Waze's speed camera alert */
        hint->camera = 1;
        at += 7;
    } else if (!strncmp(at, " hint ", 6)) {
        at += 6;
        hint->arrow = (int)strtol(at, &at, 10);
        hint->exit = (int)strtol(at, &at, 10);
        hint->exit_angle = (int)strtol(at, &at, 10);
    } else
        return 0;
    while (*at == ' ')
        at++;
    n = strcspn(at, " \n");
    if (hint->arrow < 0 || hint->arrow >= PN_ARROW_COUNT || !n || n >= sizeof hint->distance || at[n] != ' ')
        return 0;
    memcpy(hint->distance, at, n);
    at += n + 1;
    hint->unit = "m";
    for (i = 0; i < 5; i++)
        if (!strncmp(at, units[i], strlen(units[i])) && at[strlen(units[i])] == '\n')
            hint->unit = units[i];
    end = strchr(at, '\n');
    if (end) {
        end++;
        end[strcspn(end, "\n")] = 0;
        snprintf(hint->road, sizeof hint->road, "%s", end);
    }
    *note = hint->camera ? "Waze: speed camera" : "Waze picture";
    return 1;
}

static int cmd_serve(void)
{
    char path[200], text[32];
    int other;
    mkdir(g_state, 0775);
    other = running_pid();
    if (other && other != (int)getpid()) {
        printf("already running (pid %d)\n", other);
        return 0;
    }
    path_in_state(path, sizeof path, "playnav.pid");
    snprintf(text, sizeof text, "%d\n", (int)getpid());
    write_whole(path, text);
    load_config();
    start_displays();
    hud_claim(0);                    /* left over from a run that did not end cleanly: so is its hint */
    g_shown = state_has("shown");
    g_song_shown = g_shown;              /* its line too */
    g_shown_hint.arrow = -1;             /* which one is not known: no picture is taken for it */
    pn_session_init(&g_session);
    skip_old_stream();
    restore_switch("off", 0);
    restore_switch("media", g_media);
    restore_switch("lanes", g_lanes);
    restore_switch("song", g_song);
    signal(SIGNAL_TERMINATE, on_terminate);
    log_line("playnav " PN_VERSION " start: target=%s stale_s=%ld grace_s=%ld wait_s=%ld lanes=%s media=%s "
             "session_process=%s%s", g_auto ? "auto" : g_target, g_stale_s, g_grace_s, g_wait_s,
             state_has("lanes") ? "on" : "off", g_media ? "on" : "off", g_session_process[0] ? g_session_process : "-", g_sink[0] ? " (sink)" : "");
    int hook_follows = -1;               /* the hints switch the hook was last set for */
    int layout_ms = 0;
    struct nbte_power power;             /* the pace of this loop; the owner's file can change it */
    static const struct pn_hint sample = { PN_RIGHT, "300", "m", "", 0, 0, 0 };
    reload_layout();
    nbte_power_init(&power, "playnav", POLL_MS, IDLE_MS, SETTLE_MS);
    while (!g_stop) {
        struct pn_hint hint;
        struct pn_track track;
        struct pn_lane_set lanes;
        const struct pn_hint *wanted;
        const char *note = "";
        int enabled = !state_has("off"), media = state_has("media"), yielding = state_has("yield");
        int lanes_on = state_has("lanes");
        int have, have_track, have_lanes, stale;
        if (g_hook && enabled != hook_follows) {   /* hook=auto: the hook in while hints are on, out when off */
            char message[300];
            hook_follows = enabled;
            if (enabled && !hook_is_on()) {
                hook_on(message, sizeof message), log_line("hints on: %s", message);
                /* The iAP2 process that runs now started without the hook (from the stock binary, not from our
                 * copy): nothing reaches us until the phone reconnects. Said on the screen, not only in the log. */
                g_hook_waiting = hook_is_on() && unhooked_session_runs();
                if (g_hook_waiting)
                    log_line("the iAP2 process started before the hook: hints from the next CarPlay connect");
            }
            else if (!enabled && hook_is_on())
                hook_off(message, sizeof message), log_line("hints off: %s", message);
        }
        if (state_has("hook-flip")) {    /* hook-flip: the hook on <-> off once (RAM only) */
            char message[300], path[200];
            path_in_state(path, sizeof path, "hook-flip");
            unlink(path);
            if (hook_is_on())
                hook_off(message, sizeof message);
            else {
                hook_on(message, sizeof message);
                g_hook_waiting = hook_is_on() && unhooked_session_runs();
            }
            log_line("screen: %s", message);
        }
        if (g_auto && g_detect_at >= 0 && (long)time(0) >= g_detect_at)
            detect_displays();
        read_stream();
        watch_session();
        have = pn_hint(&g_session, &hint);
        if (have && enabled && !g_waze_pid)
            record_unknown(&hint);
        stale = g_stale_s > 0 && g_last_guidance >= 0 && (long)time(0) - g_last_guidance >= g_stale_s;
        wanted = wanted_hint(&hint, have, &note);
        if (waze_child(enabled && !yielding
                       && (g_waze == 2 || (g_waze && pn_source_without_guidance(&g_session))))) {
            /* the picture is the source: the phone's own hint is not there */
            int read = waze_hint(&hint, &note);
            have = read > 0;
            wanted = have ? &hint : 0;
            stale = 0;
            if (read < 0)
                note = "Waze: no picture";
            else
                g_waze_alive_at = (long)time(0);
        }
        if (yielding)
            note = "BMW nav guides";
        if (!enabled || stale || yielding)
            wanted = 0;
        if (nbte_power_every(&power, &layout_ms, LAYOUT_MS))
            reload_layout();
        if (!yielding && preview_on()) {
            wanted = &sample;
            note = "Sample hint for the settings";
        }
        have_track = pn_track(&g_session, &track);
        if (!wanted && g_shown)
            show_song(0, 1);                 /* the line goes before the arrow; it comes back alone if there is time */
        have_lanes = wanted && pn_lanes(&g_session, &lanes);
        if (!wanted || !lanes_on)
            show_lanes(0);                   /* the row goes before the arrow */
        show(wanted);
        if (wanted && lanes_on && g_shown)
            show_lanes(have_lanes ? &lanes : 0);
        show_song(state_has("song") && enabled && have_track && !yielding ? &track : 0, g_shown);
        show_track(media && enabled && have_track && !(g_stale_s > 0 && g_last_bytes >= 0
                                                       && (long)time(0) - g_last_bytes >= g_stale_s) ? &track : 0);
        write_screen(wanted ? wanted : have ? &hint : 0, have_track ? &track : 0, enabled, media,
                     have_lanes ? &lanes : 0, note);
        usleep((unsigned)nbte_power_next(&power, wanted || g_shown || g_song_shown || g_waze_pid) * 1000u);
    }
    g_retry_at = g_media_retry_at = 0;
    show_lanes(0);
    show_song(0, 0);
    show(0);
    show_track(0);
    waze_child(0);                       /* after the hint is gone: the reader may take its time */
    if (g_waze_pid)
        wait_or_kill(g_waze_pid, 0, WAZE_STOP_S * 1000);
    nbte_tile_info_clear("PlayNav");
    log_line("stopped");
    return 0;
}

int main(int argc, char **argv)
{
    const char *command = argc > 1 ? argv[1] : "status";
    int i;
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--state") && i + 1 < argc) {
            snprintf(g_state, sizeof g_state, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--dir") && i + 1 < argc) {
            snprintf(g_dir, sizeof g_dir, "%s", argv[++i]);
        } else {
            printf("unknown option %s\n", argv[i]);
            return 64;
        }
    }
    if (strcmp(g_state, "/dev/shmem/playnav"))
        snprintf(owner_dir, sizeof owner_dir, "%s/owner", g_state);
    /* the plugin starts us as plain "playnav-qnx": spawn() needs the path, so take it from --dir */
    if (strchr(argv[0], '/'))
        snprintf(g_self, sizeof g_self, "%s", argv[0]);
    else
        snprintf(g_self, sizeof g_self, "%s/playnav-qnx", g_dir);
    if (!strcmp(command, "serve"))
        return cmd_serve();
    if (!strcmp(command, "waze"))
        return cmd_waze();
    if (!strcmp(command, "grab"))
        return cmd_grab();
    if (!strcmp(command, "stop"))
        return cmd_stop();
    if (!strcmp(command, "status"))
        return cmd_status();
    if (!strcmp(command, "hook-on") || !strcmp(command, "hook-off") || !strcmp(command, "hook-status"))
        return cmd_hook(command);
    printf("playnav " PN_VERSION "\nusage: playnav-qnx serve|stop|status|waze|grab|hook-on|hook-off|hook-status"
           " [--state DIR] [--dir PLUGIN_DIR]\n");
    return 64;
}
