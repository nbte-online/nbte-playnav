/* pn_hook.c - libpnhook.so: asks the iPhone for route guidance on behalf of the head unit's iAP2 process (mm-ipod)
 * and copies the answers to PlayNav's stream file. Loaded into mm-ipod with LD_PRELOAD; it stands in front of the C
 * library's read() and write() and touches only the descriptor the iAP2 link runs on.
 *
 * The stock driver never announces a route guidance display, so the phone never sends guidance. This library:
 *   accessory -> phone  adds route guidance to the driver's IdentificationInformation (0x1D01): 0x5200/0x5203 to the
 *                       messages the accessory sends, 0x5201/0x5202/0x5204 to the ones it receives, and one
 *                       RouteGuidanceDisplayComponent (parameter 30);
 *                       once the phone answered IdentificationAccepted (0x1D02) and AuthenticationSucceeded (0xAA05)
 *                       sends one StartRouteGuidanceUpdates (0x5200) of its own. That packet takes the next link
 *                       sequence number, so the driver's later packets go out one higher and the phone's
 *                       acknowledgements come back one lower: neither side sees a gap. Until the phone
 *                       acknowledges it, the packet goes again (same number) before a driver packet at least
 *                       PNHOOK_RETRY_S seconds later, at most twice: the driver does not know it and cannot repeat it.
 *   phone -> accessory  RouteGuidanceUpdate / ManeuverUpdate / LaneGuidance packets are appended to the stream file
 *                       and the driver gets an empty PowerUpdate (0xAE01) with the same header instead: it does not
 *                       know the guidance messages and leaks a buffer on every one of them.
 *                       Link synchronisation and NowPlayingUpdate (0x5001) packets are copied to the stream as well
 *                       and go to the driver unchanged.
 * Restart (PlayNav 0.8.4): the PlayNav screen's "Restart CarPlay" writes the time of the press to the restart request;
 * the HMI may not signal mm-ipod, so the hook looks for that file at most once a second from mm-ipod's own read() and
 * write() calls and, when it is at most RESTART_FRESH_S old, removes it and ends mm-ipod with SIGTERM: the head
 * unit starts a new CarPlay session, as after reconnecting the phone. An older request is only removed.
 * Everything else passes through byte for byte. If the phone rejects the changed identification, the library stops
 * changing anything until the process ends.
 *
 * The transport is the descriptor whose write() starts with the iAP2 detect sequence or a link packet (at least the
 * first two bytes in one call).
 *
 * Environment:  PNHOOK_STREAM  the stream file (default /dev/shmem/playnav/stream)
 *               PNHOOK_LOG     the log, at most 64 KB (default /dev/shmem/playnav/hook.log)
 *               PNHOOK_RESTART the restart request (default: "restart-carplay" next to the stream file)
 *               PNHOOK_RETRY_S seconds before StartRouteGuidanceUpdates goes again when not acknowledged (default 2)
 *
 * -DPN_HOOK_TEST (host tests, tests/hook_host.c): the entry points are pn_hook_read() / pn_hook_write() and the real
 * functions are the C library's.
 *
 * NOT VERIFIED ON A CAR. The protocol facts (which parameters, the 0xAE01 substitute, the order of the handshake)
 * are the findings of st1ng/nbtevo-carplay-advanced; the code is PlayNav's own.
 */
#include "qnxmini.h"

#ifdef QNX_TARGET
#define hook_errno qm_errno
#define HOOK_EINTR 4
#define HOOK_EAGAIN 11
#define HOOK_ENOSYS 89
#else
#include <errno.h>
#define hook_errno errno
#define HOOK_EINTR EINTR
#define HOOK_EAGAIN EAGAIN
#define HOOK_ENOSYS ENOSYS
#endif

typedef unsigned char u8;

#define HOLD_MAX 4096                /* the longest packet kept whole (pn_iap2.c reads no longer ones either) */
#define CHUNK 4096                   /* the most one read() takes from the transport */
#define STREAM_CAP (1024 * 1024)     /* nobody reads the stream: start it over */
#define LOG_CAP (64 * 1024)

#define SYN 0x80
#define ACK 0x40
#define IDENTIFICATION 0x1D01
#define IDENTIFICATION_ACCEPTED 0x1D02
#define IDENTIFICATION_REJECTED 0x1D03
#define AUTHENTICATION_SUCCEEDED 0xAA05
#define START_ROUTE_GUIDANCE 0x5200
#define STOP_ROUTE_GUIDANCE 0x5203
#define ROUTE_GUIDANCE_UPDATE 0x5201
#define MANEUVER_UPDATE 0x5202
#define LANE_GUIDANCE 0x5204
#define NOW_PLAYING_UPDATE 0x5001
#define POWER_UPDATE 0xAE01
#define COMPONENT_ID 0x504E          /* our RouteGuidanceDisplayComponent, "PN" */
#define COMPONENT_NAME "PlayNav"
#define START_TRIES 3                /* our packet goes at most this often */
#define CAREFUL_PACKETS 100          /* after this many driver packets no packet older than ours can come */

typedef ssize_t (*read_function)(int, void *, size_t);
typedef ssize_t (*write_function)(int, const void *, size_t);
static read_function real_read;
static write_function real_write;
static volatile int g_ready;         /* 0 not set up, 1 setting up, 2 ready */

static char g_stream[200] = "/dev/shmem/playnav/stream";
static char g_log[200] = "/dev/shmem/playnav/hook.log";
static char g_restart[220];                /* "" until set_up: next to the stream unless PNHOOK_RESTART names it */
#define RESTART_FRESH_S 15
#define RESTART_EVERY_MS 1000

/* The link, shared by the reading and the writing thread: plain numbers, each written by one side. */
static volatile int g_fd = -1;               /* the transport */
static volatile int g_control_session;       /* 0 = not known yet */
static volatile int g_peer_max;              /* the longest packet the phone takes; 0 = not known */
static volatile int g_patched, g_accepted, g_authenticated, g_injected, g_give_up;
static volatile int g_delta;                 /* packets of our own in the accessory's numbering */
static volatile int g_inject_base;           /* the driver's sequence number just before our packet */
static volatile int g_inject_wire;           /* our packet's sequence number */
static volatile int g_after_inject;          /* driver packets since, up to CAREFUL_PACKETS */
static u8 g_start[40];                       /* our packet, for a repeat */
static unsigned g_start_length;
static volatile int g_start_acknowledged, g_start_tries;
static long g_start_at, g_retry_s = 2;
static volatile int g_up_sequence, g_up_acknowledge, g_up_known;     /* from the driver's last header */
static volatile int g_down_restart;          /* the transport changed: the reading side starts over */
static volatile int g_up_lock, g_down_lock;

/* ---- small things -------------------------------------------------------------------------------------------- */
static unsigned be16(const u8 *p) { return (unsigned)(p[0] << 8 | p[1]); }
static void put16(u8 *p, unsigned value) { p[0] = (u8)(value >> 8); p[1] = (u8)value; }

static unsigned sum8(const u8 *p, unsigned n)
{
    unsigned sum = 0;
    while (n--)
        sum += *p++;
    return sum & 0xFF;
}

static u8 checksum(const u8 *p, unsigned n) { return (u8)(0x100 - sum8(p, n)); }

/* The threads of mm-ipod run at fixed priorities: a waiter must sleep, not spin, or the holder never runs. */
static void lock(volatile int *held)
{
    while (__sync_lock_test_and_set(held, 1))
        usleep(1000);
}

static void unlock(volatile int *held) { __sync_lock_release(held); }

static int write_all(int fd, const u8 *p, size_t n)
{
    int idle = 0;
    while (n) {
        ssize_t done = real_write(fd, p, n);
        if (done > 0) {
            p += done;
            n -= (size_t)done;
            idle = 0;
        } else if ((done == 0 || hook_errno == HOOK_EINTR || hook_errno == HOOK_EAGAIN) && ++idle < 3000) {
            usleep(1000);
        } else {
            return -1;
        }
    }
    return 0;
}

static void make_parent(const char *path)
{
    char dir[200];
    char *slash;
    snprintf(dir, sizeof dir, "%s", path);
    slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        mkdir(dir, 0775);
    }
}

static int open_append(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) {
        make_parent(path);
        fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    }
    return fd;
}

#ifdef QNX_TARGET
struct hook_timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int clock, struct hook_timespec *out);   /* QNX libc; CLOCK_MONOTONIC is 2 there */
#define HOOK_MONOTONIC 2
#else
#include <time.h>
#define hook_timespec timespec
#define HOOK_MONOTONIC CLOCK_MONOTONIC
#endif

static long monotonic_ms(void)
{
    struct hook_timespec now;
    if (clock_gettime(HOOK_MONOTONIC, &now) != 0)
        return 0;
    return (long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void hook_log(const char *format, ...)
{
    char line[200];
    va_list ap;
    int n, k, fd, saved = hook_errno;
    static long first_ms = -1;
    long ms = monotonic_ms();
    if (first_ms < 0)
        first_ms = ms;
    ms -= first_ms;                         /* milliseconds since the hook's first line: where the start waits */
    k = snprintf(line, sizeof line, "+%ld.%03ld ", ms / 1000, ms % 1000);
    va_start(ap, format);
    n = vsnprintf(line + k, sizeof line - 1 - k, format, ap);
    va_end(ap);
    if (n < 0)
        return;
    n += k;
    if (n > (int)sizeof line - 2)
        n = (int)sizeof line - 2;
    line[n++] = '\n';
    fd = open_append(g_log);
    if (fd >= 0) {
        if (lseek(fd, 0, SEEK_END) < LOG_CAP)
            real_write(fd, line, (size_t)n);
        close(fd);
    }
    hook_errno = saved;
}

/* One packet with one write(): the daemon reading the file never sees half a packet for long, and it empties the
 * file by cutting it to zero, which only an appending writer survives. */
static void tee(const u8 *packet, unsigned total)
{
    int fd = open_append(g_stream), saved = hook_errno;
    if (fd < 0)
        return;
    if (lseek(fd, 0, SEEK_END) > STREAM_CAP)
        ftruncate(fd, 0);
    real_write(fd, packet, total);
    close(fd);
    hook_errno = saved;
}

static void set_up(void)
{
    const char *value;
    int waited;
    if (g_ready == 2)
        return;
    if (__sync_lock_test_and_set(&g_ready, 1)) {     /* another thread is setting up: give it a moment */
        for (waited = 0; g_ready == 1 && waited < 200; waited++)
            usleep(1000);
        return;
    }
#ifdef PN_HOOK_TEST
    real_read = read;
    real_write = write;
#else
    {
        /* QNX 6.5 has no usable RTLD_NEXT: take the functions from the C library by name. */
        void *libc = dlopen("libc.so.3", QM_RTLD_NOW);
        if (libc) {
            real_read = (read_function)dlsym(libc, "read");
            real_write = (write_function)dlsym(libc, "write");
        }
    }
#endif
    if ((value = getenv("PNHOOK_STREAM")) != 0 && *value && strlen(value) < sizeof g_stream)
        snprintf(g_stream, sizeof g_stream, "%s", value);
    if ((value = getenv("PNHOOK_RETRY_S")) != 0 && *value)
        g_retry_s = strtol(value, 0, 10);
    if ((value = getenv("PNHOOK_LOG")) != 0 && *value && strlen(value) < sizeof g_log)
        snprintf(g_log, sizeof g_log, "%s", value);
    if ((value = getenv("PNHOOK_RESTART")) != 0 && *value && strlen(value) < sizeof g_restart) {
        snprintf(g_restart, sizeof g_restart, "%s", value);
    } else {
        const char *slash = strrchr(g_stream, '/');
        int folder = slash ? (int)(slash - g_stream) : 0;
        snprintf(g_restart, sizeof g_restart, "%.*s%srestart-carplay", folder, g_stream, slash ? "/" : "");
    }
    if (real_read && real_write) {
        g_ready = 2;
        hook_log("pnhook: loaded, pid %d", (int)getpid());
    } else {
        g_ready = 0;
    }
}

/* ---- the link ------------------------------------------------------------------------------------------------ */
static void link_reset(void)
{
    g_patched = g_accepted = g_authenticated = g_injected = 0;
    g_start_acknowledged = g_start_tries = 0;
    g_delta = g_after_inject = 0;
    g_up_known = 0;
}

static int valid_header(const u8 *p) { return be16(p + 2) >= 9 && sum8(p, 9) == 0; }

static int payload_sound(const u8 *packet, unsigned total)
{
    return total >= 11 && sum8(packet + 9, total - 9) == 0;
}

/* The first control message of a packet on the control session; 0 when it is something else. */
static unsigned message_of(const u8 *packet, unsigned total)
{
    int session = g_control_session;
    if (total < 16 || (session && packet[7] != session) || packet[9] != 0x40 || packet[10] != 0x40)
        return 0;
    return be16(packet + 13);
}

static int is_guidance(unsigned message)
{
    return message == ROUTE_GUIDANCE_UPDATE || message == MANEUVER_UPDATE || message == LANE_GUIDANCE;
}

/* Every message in the packet is a guidance message: only then the driver loses nothing with the substitute. */
static int only_guidance(const u8 *packet, unsigned total)
{
    const u8 *payload = packet + 9;
    unsigned length = total - 10, at = 0;
    while (at < length) {
        unsigned size;
        if (length - at < 6 || payload[at] != 0x40 || payload[at + 1] != 0x40)
            return 0;
        size = be16(payload + at + 2);
        if (size < 6 || size > length - at || !is_guidance(be16(payload + at + 4)))
            return 0;
        at += size;
    }
    return 1;
}

/* Link synchronisation payload: version, outstanding packets, longest packet (2), timeouts (2 + 2), retransmissions,
 * cumulative acknowledgements, then three bytes per session: id, type (0 = control), version. */
static void learn_from_syn(const u8 *packet, unsigned total, int from_phone)
{
    unsigned at;
    if (total < 9 + 10 + 1)
        return;
    if (from_phone)
        g_peer_max = (int)be16(packet + 9 + 2);
    for (at = 9 + 10; at + 3 <= total - 1; at += 3)
        if (packet[at + 1] == 0) {
            g_control_session = packet[at];
            return;
        }
}

/* ---- accessory -> phone -------------------------------------------------------------------------------------- */
static u8 u_in[HOLD_MAX];            /* the start of a driver packet, not sent yet */
static unsigned u_len;
static unsigned u_pass;              /* bytes of a long packet that go straight through */
static u8 u_out[HOLD_MAX + 128];

static unsigned put_parameter(u8 *out, unsigned id, const u8 *data, unsigned size)
{
    put16(out, size + 4);
    put16(out + 2, id);
    if (size)
        memcpy(out + 4, data, size);
    return size + 4;
}

static unsigned put_number(u8 *out, unsigned id, unsigned value)
{
    u8 data[2];
    put16(data, value);
    return put_parameter(out, id, data, 2);
}

static int lists_message(const u8 *list, unsigned size, unsigned message)
{
    unsigned at;
    for (at = 0; at + 2 <= size; at += 2)
        if (be16(list + at) == message)
            return 1;
    return 0;
}

/* IdentificationInformation with route guidance added, as a new packet in out (the header's checksum is left to
 * seal()); 0 when the packet is not what we expect, and then it goes out as the driver wrote it. */
static unsigned patch_identification(const u8 *packet, unsigned total, u8 *out)
{
    static const unsigned sent[] = { START_ROUTE_GUIDANCE, STOP_ROUTE_GUIDANCE };
    static const unsigned received[] = { ROUTE_GUIDANCE_UPDATE, MANEUVER_UPDATE, LANE_GUIDANCE };
    static const char name[] = COMPONENT_NAME;
    const u8 *message = packet + 9;
    unsigned length = total - 10, at = 6, to = 9 + 6, seen = 0, group, i;
    u8 component[64];
    if (!payload_sound(packet, total) || be16(message + 2) != length)
        return 0;
    while (at < length) {
        unsigned size, id, count = 0;
        const unsigned *extra = 0;
        if (length - at < 4)
            return 0;
        size = be16(message + at);
        id = be16(message + at + 2);
        if (size < 4 || size > length - at || id == 30)
            return 0;                        /* damaged, or the driver has a guidance display of its own */
        if (id == 6) {
            extra = sent;
            count = 2;
        } else if (id == 7) {
            extra = received;
            count = 3;
        }
        memcpy(out + to, message + at, size);
        if (extra) {
            if (lists_message(message + at + 4, size - 4, extra[0]) || (seen & (1u << (id - 6))))
                return 0;
            for (i = 0; i < count; i++)
                put16(out + to + size + 2 * i, extra[i]);
            put16(out + to, size + 2 * count);
            to += 2 * count;
            seen |= 1u << (id - 6);
        }
        to += size;
        at += size;
    }
    if (seen != 3)
        return 0;
    group = put_number(component, 0, COMPONENT_ID);
    group += put_parameter(component + group, 1, (const u8 *)name, sizeof name);     /* UTF-8 with its NUL */
    group += put_number(component + group, 2, 0x100);        /* longest current road name */
    group += put_number(component + group, 3, 0x100);        /* longest destination name */
    group += put_number(component + group, 4, 0x100);        /* longest road name after the maneuver */
    group += put_number(component + group, 5, 0x100);        /* longest maneuver description */
    group += put_number(component + group, 6, 6);            /* maneuvers kept */
    group += put_number(component + group, 7, 0x100);        /* longest lane guidance description */
    group += put_number(component + group, 8, 6);            /* lane guidances kept */
    to += put_parameter(out + to, 30, component, group);
    if (to + 1 > 0xFFFF || (g_peer_max && to + 1 > (unsigned)g_peer_max))
        return 0;
    memcpy(out, packet, 9);
    put16(out + 2, to + 1);
    memcpy(out + 9, message, 6);
    put16(out + 9 + 2, to - 9);
    out[to] = checksum(out + 9, to - 9);
    return to + 1;
}

/* The driver's sequence number as the phone must see it, and the header's checksum. A packet the driver repeats
 * from before ours keeps its number; an acknowledgement without payload carries the latest number, which is ours. */
static void seal(u8 *header, unsigned total)
{
    if (g_delta) {
        unsigned after = (u8)(header[5] - g_inject_base);
        if (g_after_inject < CAREFUL_PACKETS)
            g_after_inject++;
        if (g_after_inject >= CAREFUL_PACKETS || (after == 0 ? total <= 9 : after < 128))
            header[5] = (u8)(header[5] + g_delta);
    }
    header[8] = checksum(header, 8);
}

static void note_header(const u8 *header)
{
    g_up_sequence = header[5];
    if (header[4] & ACK) {
        g_up_acknowledge = header[6];
        g_up_known = 2;                      /* what to acknowledge is known too */
    } else if (!g_up_known) {
        g_up_known = 1;
    }
}

/* Between two driver packets: our StartRouteGuidanceUpdates, once. A real iPhone ignores it before both the
 * identification and the authentication are through. `next` is the header of the driver packet that follows; ours
 * acknowledges what that one does. */
static int inject_if_due(int fd, const u8 *next)
{
    u8 packet[40];
    unsigned at = 9 + 6;
    if (g_injected || g_give_up || !g_patched || !g_accepted || !g_authenticated || !g_control_session ||
        !g_up_known || (g_up_known != 2 && !(next[4] & ACK)))
        return 0;
    at += put_number(packet + at, 0, COMPONENT_ID);
    at += put_parameter(packet + at, 1, 0, 0);       /* also: the source's name, */
    at += put_parameter(packet + at, 2, 0, 0);       /* whether it supports route guidance, */
    at += put_parameter(packet + at, 3, 0, 0);       /* exit information */
    packet[9] = 0x40;
    packet[10] = 0x40;
    put16(packet + 11, at - 9);
    put16(packet + 13, START_ROUTE_GUIDANCE);
    packet[at] = checksum(packet + 9, at - 9);
    packet[0] = 0xFF;
    packet[1] = 0x5A;
    put16(packet + 2, at + 1);
    packet[4] = ACK;
    packet[5] = (u8)(g_up_sequence + g_delta + 1);
    packet[6] = (next[4] & ACK) ? next[6] : (u8)g_up_acknowledge;
    packet[7] = (u8)g_control_session;
    packet[8] = checksum(packet, 8);
    g_inject_base = g_up_sequence;
    g_inject_wire = packet[5];
    g_after_inject = 0;
    g_delta = g_delta + 1;
    g_injected = 1;
    memcpy(g_start, packet, at + 1);
    g_start_length = at + 1;
    g_start_acknowledged = 0;
    g_start_tries = 1;
    g_start_at = (long)time(0);
    hook_log("pnhook: StartRouteGuidanceUpdates sent, sequence %d", (int)packet[5]);
    return write_all(fd, packet, at + 1);
}

/* Our packet once more, under its own number, when the phone has not acknowledged it for a while. It acknowledges
 * what the driver's next packet does: never more than the driver has received. */
static int repeat_if_due(int fd, const u8 *next)
{
    long now;
    if (!g_injected || g_start_acknowledged || g_start_tries >= START_TRIES || g_give_up)
        return 0;
    now = (long)time(0);
    if (now - g_start_at < g_retry_s)
        return 0;
    if (next[4] & ACK)
        g_start[6] = next[6];
    g_start[8] = checksum(g_start, 8);
    g_start_tries++;
    g_start_at = now;
    hook_log("pnhook: StartRouteGuidanceUpdates not acknowledged, sent again (%d)", g_start_tries);
    return write_all(fd, g_start, g_start_length);
}

/* Sends the first bytes of u_in as they are. */
static int up_raw(int fd, unsigned count)
{
    if (write_all(fd, u_in, count) < 0)
        return -1;
    u_len -= count;
    memmove(u_in, u_in + count, u_len);
    return 0;
}

/* Decides about the bytes in u_in. Returns how long u_in must grow before the next decision, 0 when it sent
 * something (ask again), -1 when the transport failed. */
static int up_step(int fd)
{
    u8 *p = u_in;
    u8 header[9];
    u8 *out = u_in;
    unsigned total, count;
    if (!u_len)
        return 1;
    if (p[0] != 0xFF) {
        for (count = 1; count < u_len && p[count] != 0xFF; count++) {
        }
        return up_raw(fd, count);
    }
    if (u_len < 2)
        return 2;
    if (p[1] != 0x5A)
        return up_raw(fd, 1);
    if (u_len < 9)
        return 9;
    if (!valid_header(p))
        return up_raw(fd, 1);
    total = be16(p + 2);
    if (total > HOLD_MAX) {                  /* too long to keep: the header now, the rest as it comes */
        if (!(p[4] & SYN) && (inject_if_due(fd, p) < 0 || repeat_if_due(fd, p) < 0))
            return -1;
        note_header(p);
        memcpy(header, p, 9);
        seal(header, total);
        u_len = 0;
        u_pass = total - 9;
        return write_all(fd, header, 9) < 0 ? -1 : 0;
    }
    if (u_len < total)
        return (int)total;
    if (p[4] & SYN) {
        link_reset();
        learn_from_syn(p, total, 0);
        note_header(p);
    } else {
        if (inject_if_due(fd, p) < 0 || repeat_if_due(fd, p) < 0)
            return -1;
        note_header(p);
        if (message_of(p, total) == IDENTIFICATION && !g_give_up) {
            count = patch_identification(p, total, u_out);
            if (count) {
                out = u_out;
                total = count;
                g_patched = 1;
                hook_log("pnhook: identification with route guidance, %u bytes", count);
            } else {
                hook_log("pnhook: identification left as it is");
            }
        }
        seal(out, total);
    }
    u_len = 0;
    return write_all(fd, out, total) < 0 ? -1 : 0;
}

static ssize_t up_write(int fd, const u8 *data, size_t n)
{
    size_t at = 0;
    int need;
    while (at < n) {
        size_t count;
        if (u_pass) {
            count = n - at < u_pass ? n - at : u_pass;
            if (write_all(fd, data + at, count) < 0)
                return -1;
            u_pass -= (unsigned)count;
            at += count;
            continue;
        }
        if (!u_len) {                        /* bytes that start no packet go out in one piece */
            size_t end = at;
            while (end < n && !(data[end] == 0xFF && (end + 1 == n || data[end + 1] == 0x5A)))
                end++;
            if (end > at) {
                if (write_all(fd, data + at, end - at) < 0)
                    return -1;
                at = end;
                continue;
            }
        }
        need = up_step(fd);
        if (need < 0)
            return -1;
        if (need == 0)
            continue;
        count = (size_t)need - u_len < n - at ? (size_t)need - u_len : n - at;
        memcpy(u_in + u_len, data + at, count);
        u_len += (unsigned)count;
        at += count;
    }
    while (!u_pass && u_len) {               /* what is complete goes out now */
        need = up_step(fd);
        if (need < 0)
            return -1;
        if (need > (int)u_len)
            break;
    }
    return (ssize_t)n;
}

/* ---- phone -> accessory -------------------------------------------------------------------------------------- */
static u8 d_in[HOLD_MAX + CHUNK];    /* bytes from the phone we cannot decide about yet */
static unsigned d_len;
static unsigned d_pass;              /* bytes of the current packet that go straight through */
static u8 d_out[HOLD_MAX + CHUNK + 16];      /* for the driver */
static unsigned d_out_len, d_out_at;
static unsigned long g_guidance_packets;

static void down_out(const u8 *p, unsigned n)
{
    memcpy(d_out + d_out_len, p, n);
    d_out_len += n;
}

/* The phone acknowledges our packet too; the driver must not hear of it. */
static void down_header(const u8 *packet)
{
    u8 header[9];
    memcpy(header, packet, 9);
    if ((header[4] & ACK) && g_injected && !g_start_acknowledged && (u8)(header[6] - g_inject_wire) < 128)
        g_start_acknowledged = 1;
    if ((header[4] & ACK) && g_delta &&
        (g_after_inject >= CAREFUL_PACKETS || (u8)(header[6] - g_inject_wire) < 128)) {
        header[6] = (u8)(header[6] - g_delta);
        header[8] = checksum(header, 8);
    }
    down_out(header, 9);
}

static void down_substitute(const u8 *packet)
{
    u8 small[16];
    memcpy(small, packet, 9);
    put16(small + 2, 16);
    small[8] = checksum(small, 8);
    small[9] = 0x40;
    small[10] = 0x40;
    put16(small + 11, 6);
    put16(small + 13, POWER_UPDATE);
    small[15] = checksum(small + 9, 6);
    down_header(small);
    down_out(small + 9, 7);
}

/* Moves what is decided from d_in to d_out. Only the start of a packet we must see whole (or cannot name yet) stays
 * behind: everything else reaches the driver in the same read(), a wireless transport tells it about new data once. */
static void down_process(void)
{
    unsigned at = 0;
    for (;;) {
        const u8 *p = d_in + at;
        unsigned have = d_len - at, total, message;
        if (!have)
            break;
        if (d_pass) {
            unsigned count = have < d_pass ? have : d_pass;
            down_out(p, count);
            at += count;
            d_pass -= count;
            continue;
        }
        if (p[0] != 0xFF || (have >= 2 && p[1] != 0x5A)) {
            down_out(p, 1);
            at++;
            continue;
        }
        if (have < 9)
            break;
        if (!valid_header(p)) {
            down_out(p, 1);
            at++;
            continue;
        }
        total = be16(p + 2);
        if (p[4] & SYN) {
            if (total <= HOLD_MAX) {
                if (have < total)
                    break;
                link_reset();
                learn_from_syn(p, total, 1);
                tee(p, total);
                down_out(p, total);
                at += total;
                continue;
            }
        } else if (total >= 16) {
            if (have < 15)
                break;
            message = message_of(p, total);
            if (message == IDENTIFICATION_ACCEPTED) {
                g_accepted = 1;
            } else if (message == AUTHENTICATION_SUCCEEDED) {
                g_authenticated = 1;
            } else if (message == IDENTIFICATION_REJECTED && g_patched && !g_give_up) {
                g_give_up = 1;
                hook_log("pnhook: the phone rejected the identification, route guidance is off");
            } else if ((is_guidance(message) || message == NOW_PLAYING_UPDATE) && total <= HOLD_MAX) {
                if (have < total)
                    break;
                if (payload_sound(p, total)) {
                    tee(p, total);
                    if (is_guidance(message) && only_guidance(p, total)) {
                        if (!g_guidance_packets++)
                            hook_log("pnhook: the first route guidance packet");
                        down_substitute(p);
                        at += total;
                        continue;
                    }
                }
            }
        }
        down_header(p);
        at += 9;
        d_pass = total - 9;
    }
    d_len -= at;
    memmove(d_in, d_in + at, d_len);
}

static ssize_t down_read(int fd, u8 *buffer, size_t n)
{
    for (;;) {
        ssize_t got;
        if (g_down_restart) {
            g_down_restart = 0;
            d_len = d_pass = d_out_len = d_out_at = 0;
        }
        if (d_out_at < d_out_len) {
            size_t count = d_out_len - d_out_at < n ? d_out_len - d_out_at : n;
            memcpy(buffer, d_out + d_out_at, count);
            d_out_at += (unsigned)count;
            return (ssize_t)count;
        }
        d_out_len = d_out_at = 0;
        got = real_read(fd, d_in + d_len, n < CHUNK ? n : CHUNK);
        if (g_down_restart || fd != g_fd) {          /* not our link any more: as it came */
            if (got > 0)
                memcpy(buffer, d_in + d_len, (size_t)got);
            return got;
        }
        if (got < 0)
            return got;                              /* what is held waits for the next read */
        if (got == 0) {
            if (!d_len)
                return 0;
            down_out(d_in, d_len);                   /* the end: the driver gets what was held, unchanged */
            d_len = d_pass = 0;
            continue;
        }
        d_len += (unsigned)got;
        down_process();
    }
}

/* ---- the restart request ----------------------------------------------------------------------------------------- */
/* Called from every read() and write() of mm-ipod; opens the request file at most once a RESTART_EVERY_MS. */
static void check_restart(void)
{
    static long last_ms = -1;
    static volatile int busy;
    char text[32];
    long ms = monotonic_ms(), asked, now;
    int fd, got, saved = hook_errno;
    if (g_ready != 2 || !g_restart[0] || (last_ms >= 0 && ms - last_ms < RESTART_EVERY_MS && ms >= last_ms))
        return;
    if (__sync_lock_test_and_set(&busy, 1))  /* another thread of mm-ipod looks right now */
        return;
    last_ms = ms;
    fd = open(g_restart, O_RDONLY);
    if (fd < 0) {
        hook_errno = saved;                  /* the driver's errno is left as its own call set it */
        __sync_lock_release(&busy);
        return;
    }
    got = (int)real_read(fd, text, sizeof text - 1);
    close(fd);
    text[got > 0 ? got : 0] = 0;
    asked = strtol(text, 0, 10);
    now = (long)time(0);
    if (unlink(g_restart) != 0) {
        hook_log("pnhook: restart request not removable, restart switched off");
        g_restart[0] = 0;                    /* never end mm-ipod again and again for one request */
        hook_errno = saved;
        __sync_lock_release(&busy);
        return;
    }
    hook_errno = saved;
    __sync_lock_release(&busy);
    if (asked <= 0 || now - asked > RESTART_FRESH_S || asked - now > RESTART_FRESH_S) {
        hook_log("pnhook: restart request %ld s old, dropped", now - asked);
        return;
    }
    hook_log("pnhook: restart requested: mm-ipod ends, CarPlay starts again");
    kill(getpid(), 15);                      /* SIGTERM, the same number on QNX */
}

/* ---- the two functions mm-ipod calls ------------------------------------------------------------------------- */
#ifdef PN_HOOK_TEST
#define HOOK_READ pn_hook_read
#define HOOK_WRITE pn_hook_write
ssize_t pn_hook_read(int fd, void *buffer, size_t n);
ssize_t pn_hook_write(int fd, const void *data, size_t n);
#else
#define HOOK_READ read
#define HOOK_WRITE write
#endif

/* The first bytes an accessory writes on an iAP2 transport: the detect sequence, or a link packet. */
static int starts_link(const u8 *p, size_t n, int strict)
{
    static const u8 detect[] = { 0xFF, 0x55, 0x02, 0x00, 0xEE, 0x10 };
    if (n >= sizeof detect && !memcmp(p, detect, sizeof detect))
        return 1;
    if (n >= 9 && p[0] == 0xFF && p[1] == 0x5A && valid_header(p) && (p[4] & SYN))
        return 1;
    return !strict && n >= 2 && p[0] == 0xFF && (p[1] == 0x5A || p[1] == 0x55);
}

ssize_t HOOK_READ(int fd, void *buffer, size_t n)
{
    ssize_t result;
    set_up();
    if (!real_read) {
        hook_errno = HOOK_ENOSYS;
        return -1;
    }
    check_restart();
    if (fd < 0 || fd != g_fd || !n || !buffer)
        return real_read(fd, buffer, n);
    lock(&g_down_lock);
    result = down_read(fd, (u8 *)buffer, n);
    unlock(&g_down_lock);
    return result;
}

ssize_t HOOK_WRITE(int fd, const void *data, size_t n)
{
    ssize_t result;
    set_up();
    if (!real_write) {
        hook_errno = HOOK_ENOSYS;
        return -1;
    }
    check_restart();
    if (fd < 0 || !n || !data)
        return real_write(fd, data, n);
    if (fd != g_fd) {
        if (!starts_link((const u8 *)data, n, g_fd >= 0))
            return real_write(fd, data, n);
        lock(&g_up_lock);                    /* a new transport: both directions start over */
        u_len = u_pass = 0;
        link_reset();
        g_control_session = g_peer_max = 0;
        g_down_restart = 1;
        g_fd = fd;
        hook_log("pnhook: the iAP2 transport is descriptor %d", fd);
    } else {
        lock(&g_up_lock);
    }
    result = up_write(fd, (const u8 *)data, n);
    unlock(&g_up_lock);
    return result;
}
