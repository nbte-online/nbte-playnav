/* playnav.c - CarPlay turn-by-turn hints on the instrument cluster and head-up display: the head unit side.
 *
 * iPhone --iAP2 route guidance--> head unit's iAP2 process --(a hook; NOT BUILT, see below)-->
 * the file <state>/stream (phone-to-accessory bytes, appended) --> this daemon: decode (pn_iap2.c), and for every
 * new hint run hudsend (apps/hudsend) with the HUDTerminal messages (pn_nav.c). The display firmware draws the
 * arrow and the distance itself, the same way it does for the stock navigation.
 * With media=on the track the phone plays goes to the cluster's media list the same way (pn_list.c, KIList): the
 * title with its neighbours in the play queue once they were played, else title and artist. For that hudsend
 * hosts FBlock 0xCA on the head unit; off by default until it is known not to clash with the stock HMI on a car
 * (docs/media-list-carplay-cluster.md). Nothing else is sent to the car.
 *
 *   playnav-qnx serve  [--state DIR] [--dir PLUGIN_DIR]   run (foreground; the HMI plugin spawns it detached)
 *   playnav-qnx stop   [--state DIR]                      hides the hint, then ends the daemon
 *   playnav-qnx status [--state DIR]                      print the screen text
 *
 * PLUGIN_DIR holds hudsend and the optional playnav.conf (key=value):
 *   target=both | cluster | hud | 6wa     which displays (nbte.nav profiles); default both
 *   stale_s=60                            hide the hint after this long without bytes from the phone; 0 = never
 *   media=off | on                        the playing track on the cluster's media list at start; default off
 *   sink=FILE                             tests: append the hudsend arguments to FILE instead of running hudsend
 *                                         (media list lines start with "-H ca@102")
 * State dir (default /dev/shmem/playnav, RAM): playnav.pid, stream, screen.txt, playnav.log, and two switches:
 *   off    exists = hints are switched off (the screen's button creates and removes it)
 *   media  exists = the media list is switched on (the screen's second button; media=on creates it at start)
 *   hud    exists = a hint is on the HUD (apps/hudtach gives way); PlayNav creates and removes it
 *   hold   exists = screen.txt is left alone (tools/screen_review.py in the emulator; nothing creates it on a car)
 * The stream file is emptied once it is read to its end and has grown past 256 KB.
 *
 * NOT BUILT (T12.4): the hook that fills <state>/stream. The stock head unit never asks the iPhone for route
 * guidance, so without a hook in its iAP2 process (mm-ipod) the stream stays empty and this daemon shows nothing.
 * That hook is not implemented in this repo yet, so the app is marked development=yes and the installer does not
 * offer it. A public third-party hook exists (st1ng/nbtevo-carplay-advanced); installing it on one's own car is
 * the owner's decision, not this project's. This daemon is a plain reader of the stream, so it works unchanged if
 * such a stream is ever provided.
 */
#include "pn_nav.h"
#include "pn_list.h"

#define PN_VERSION "0.2.1"
#define POLL_US 200000
#define STREAM_LIMIT (256 * 1024)
#define RETRY_S 3                    /* wait this long after a failed send */
#define HUDSEND_TIMEOUT "6"
#define SIGNAL_TERMINATE 15

static char g_state[160] = "/dev/shmem/playnav";
static char g_dir[200] = ".";
static char g_target[16] = "both";
static char g_sink[200];
static long g_stale_s = 60;

static struct pn_session g_session;
static long g_stream_offset;
static long g_last_bytes = -1;       /* time of the last bytes from the phone */
static int g_shown;                  /* a hint is on the displays */
static struct pn_hint g_shown_hint;
static unsigned long g_sent, g_failed;
static long g_retry_at;
static char g_result[64];
static char g_last_screen[PN_SCREEN_BYTES];
static volatile int g_stop;
static char g_args[PN_MAX_ARGS][PN_ARG_BYTES];

static int g_media;                  /* media=on */
static int g_track_shown;            /* the media list is on the cluster */
static struct pn_track g_shown_track;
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

static void load_config(void)
{
    char path[260], text[1024], probe[1][PN_ARG_BYTES];
    char *line = text;
    snprintf(path, sizeof path, "%s/playnav.conf", g_dir);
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
            if (!strcmp(key, "target") && strlen(value) < sizeof g_target)
                snprintf(g_target, sizeof g_target, "%s", value);
            else if (!strcmp(key, "stale_s"))
                g_stale_s = strtol(value, 0, 10);
            else if (!strcmp(key, "media"))
                g_media = !strcmp(value, "on");
            else if (!strcmp(key, "sink"))
                snprintf(g_sink, sizeof g_sink, "%s", value);
        }
        line = next;
    }
    if (pn_hide_args(g_target, probe) < 0 && strcmp(g_target, "both")) {
        log_line("unknown target %s, using both", g_target);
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

#ifdef QNX_TARGET
/* hudsend's exit status: 0 every message answered, 1 an error answer, 2 setup failed, 3 timed out; -1 not started. */
static int run_hudsend(char **args, int count, const char *host)
{
    static char program[260], name[] = "hudsend", t[] = "-t", seconds[] = HUDSEND_TIMEOUT, n[] = "-n",
                client[] = "nbte-playnav", h[] = "-H", host_word[24];
    static char env_path[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    static char env_lib[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/opt/sys/lib";
    static char env_sock[80];
    char *argv[8 + PN_MAX_ARGS], *envp[4];
    struct qm_inheritance inherit;
    const char *sock = getenv("SOCK");
    int null_fd, fd_map[3], pid, status = 0, i, envc = 0, argc = 5;
    snprintf(program, sizeof program, "%s/hudsend", g_dir);
    argv[0] = name; argv[1] = t; argv[2] = seconds; argv[3] = n; argv[4] = client;
    if (host) {
        snprintf(host_word, sizeof host_word, "%s", host);
        argv[argc++] = h;
        argv[argc++] = host_word;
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
    fd_map[0] = fd_map[1] = fd_map[2] = null_fd;
    memset(&inherit, 0, sizeof inherit);
    pid = spawn(program, 3, fd_map, &inherit, argv, envp);
    close(null_fd);
    if (pid <= 0)
        return -1;
    if (waitpid(pid, &status, 0) != pid)
        return -1;
    return (status & 0x7F) ? -1 : (status >> 8) & 0xFF;
}
#else
static int run_hudsend(char **args, int count, const char *host)
{
    (void)args;
    (void)count;
    (void)host;
    return -1;                       /* host build: only the sink */
}
#endif

/* 1 when the displays took the messages. */
static int send_args(int count, const char *what)
{
    char *args[PN_MAX_ARGS];
    int code, i;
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
    return 0;
}

static int same_hint(const struct pn_hint *a, const struct pn_hint *b)
{
    return a->arrow == b->arrow && !strcmp(a->distance, b->distance) && !strcmp(a->unit, b->unit);
}

/* Brings the displays to the wanted hint (0 = none); a failed send is tried again after RETRY_S. */
/* The HUD tachometer (apps/hudtach) draws in the same nav area and gives way while the state file "hud" exists:
 * set before the first hint goes out (with a pause for a tachometer frame already on its way), removed after the
 * hint is hidden. The cluster-only target leaves the HUD alone. */
static void hud_claim(int on)
{
    char path[200];
    int fd;
    if (!strcmp(g_target, "cluster"))
        return;
    path_in_state(path, sizeof path, "hud");
    if (!on) {
        unlink(path);
        return;
    }
    fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0)
        close(fd);
    if (access("/dev/shmem/hudtach/hudtach.pid", 0) == 0)
        usleep(300000);
}

static void show(const struct pn_hint *wanted)
{
    if ((long)time(0) < g_retry_at)
        return;
    if (!wanted) {
        if (g_shown && send_args(pn_hide_args(g_target, g_args), "hide")) {
            g_shown = 0;
            hud_claim(0);
        }
        return;
    }
    if (g_shown && same_hint(wanted, &g_shown_hint))
        return;
    if (!g_shown)
        hud_claim(1);
    /* The arrow on the display stays; only the texts change. */
    if (g_shown && wanted->arrow == g_shown_hint.arrow) {
        if (!send_args(pn_show_args(g_target, wanted, 1, g_args), "distance"))
            return;
    } else if (!send_args(pn_show_args(g_target, wanted, 0, g_args), "arrow")) {
        if (!g_shown)
            hud_claim(0);
        return;
    }
    g_shown = 1;
    g_shown_hint = *wanted;
}

/* Brings the cluster's media list to the wanted track (0 = none); a failed send is tried again after RETRY_S. */
static void show_track(const struct pn_track *wanted)
{
    char *args[PN_LIST_ARGS];
    int code, i;
    if ((long)time(0) < g_media_retry_at)
        return;
    if (wanted ? g_track_shown && !memcmp(wanted, &g_shown_track, sizeof *wanted) : !g_track_shown)
        return;
    pn_track_args(wanted, g_list_args);
    for (i = 0; i < PN_LIST_ARGS; i++)
        args[i] = g_list_args[i];
    code = g_sink[0] ? send_to_sink(args, PN_LIST_ARGS, PN_LIST_HOST) : run_hudsend(args, PN_LIST_ARGS, PN_LIST_HOST);
    if (code != 0) {
        g_media_retry_at = (long)time(0) + RETRY_S;
        log_line("media list: hudsend %s (%d)", code < 0 ? "did not run" : "failed", code);
        return;
    }
    g_track_shown = wanted != 0;
    if (wanted)
        g_shown_track = *wanted;
}

/* ---- stream and screen -------------------------------------------------------------------------------------- */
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
    if (any)
        g_last_bytes = (long)time(0);
    if (g_stream_offset > STREAM_LIMIT && (long)lseek(fd, 0, SEEK_END) == g_stream_offset) {
        ftruncate(fd, 0);
        g_stream_offset = 0;
    }
    close(fd);
}

static void write_screen(const struct pn_hint *hint, const struct pn_track *track, int enabled, int media)
{
    char text[PN_SCREEN_BYTES], path[200];
    struct pn_view view;
    if (state_has("hold")) {
        g_last_screen[0] = 0;                            /* write again once the hold is gone */
        return;
    }
    view.enabled = enabled;
    view.target = g_target;
    view.hint = hint;
    view.shown = g_shown;
    view.age_s = g_last_bytes < 0 ? -1 : (long)time(0) - g_last_bytes;
    view.guidance_messages = g_session.guidance_messages;
    view.sent = g_sent;
    view.failed = g_failed;
    view.last_result = g_result;
    view.media = media;
    view.track = track;
    pn_screen(&view, text, sizeof text);
    if (!strcmp(text, g_last_screen))
        return;
    snprintf(g_last_screen, sizeof g_last_screen, "%s", text);
    path_in_state(path, sizeof path, "screen.txt");
    write_whole(path, text);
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
    hud_claim(0);                    /* left over from a run that did not end cleanly */
    pn_session_init(&g_session);
    if (g_media) {
        path_in_state(path, sizeof path, "media");
        write_whole(path, "");
    }
    signal(SIGNAL_TERMINATE, on_terminate);
    log_line("playnav " PN_VERSION " start: target=%s stale_s=%ld media=%s%s", g_target, g_stale_s,
             g_media ? "on" : "off", g_sink[0] ? " (sink)" : "");
    while (!g_stop) {
        struct pn_hint hint;
        struct pn_track track;
        int enabled = !state_has("off"), media = state_has("media"), have, have_track, stale;
        read_stream();
        have = pn_hint(&g_session, &hint);
        stale = g_stale_s > 0 && g_last_bytes >= 0 && (long)time(0) - g_last_bytes >= g_stale_s;
        show(enabled && have && !stale ? &hint : 0);
        have_track = pn_track(&g_session, &track);
        show_track(media && enabled && !stale && have_track ? &track : 0);
        write_screen(have ? &hint : 0, have_track ? &track : 0, enabled, media);
        usleep(POLL_US);
    }
    g_retry_at = g_media_retry_at = 0;
    show(0);
    show_track(0);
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
    if (!strcmp(command, "serve"))
        return cmd_serve();
    if (!strcmp(command, "stop"))
        return cmd_stop();
    if (!strcmp(command, "status"))
        return cmd_status();
    printf("playnav " PN_VERSION "\nusage: playnav-qnx serve|stop|status [--state DIR] [--dir PLUGIN_DIR]\n");
    return 64;
}
