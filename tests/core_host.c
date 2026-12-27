/* core_host.c - host CLI around pn_iap2.c / pn_nav.c for tests/test_playnav.py and tools/screen_review.py:
 *   core_host decode CHUNK < stream      the hint after every CHUNK bytes, one line each ("-" = none); a
 *                                        roundabout exit as "left@3:-90 ..." (exit number, angle)
 *   core_host media CHUNK < stream       the media list arguments after every CHUNK bytes ("-" = no track)
 *   core_host route CHUNK < stream       after every CHUNK bytes: why route_state lanes ("-" = no lane row), where
 *                                        lanes are status/highlight/angle,angle;... ("x" = no highlight)
 *   core_host lanes TARGET [shown=CELL/HUD] STATUS[/HIGHLIGHT[/ANGLE,...]]...   the lane cell arguments ("none" =
 *                                        hide); shown: the cluster's lane cell on screen now (hex, 0 none) and
 *                                        whether the HUD's is (0/1), default shown=0/0
 *   core_host show TARGET ARROW DISTANCE UNIT [text]      the HudSend arguments, space separated;
 *                                                         ARROW@EXIT[:ANGLE] draws a roundabout exit
 *   core_host hide TARGET
 *   core_host screen ENABLED TARGET AGE MESSAGES SENT FAILED RESULT MEDIA TITLE INDEX COUNT [ARROW DISTANCE UNIT ROAD SHOWN]
 *                    TITLE "" = no track; INDEX -1 = no place in the queue
 */
#include <stdlib.h>
#include "pn_nav.h"
#include "pn_list.h"

static char g_args[PN_MAX_ARGS][PN_ARG_BYTES];

static int print_args(int count)
{
    int i;
    if (count < 0) { printf("bad target\n"); return 1; }
    for (i = 0; i < count; i++)
        printf("%s%s", i ? " " : "", g_args[i]);
    printf("\n");
    return 0;
}

/* "@3:-90" after the arrow for a roundabout exit (number and angle), else "" */
static const char *exit_note(const struct pn_hint *hint)
{
    static char note[24];
    note[0] = 0;
    if (hint->exit > 0)
        snprintf(note, sizeof note, "@%d:%d", hint->exit, hint->exit_angle);
    return note;
}

static void fill_hint(struct pn_hint *hint, char **argv)
{
    memset(hint, 0, sizeof *hint);
    char *at;
    hint->camera = !strcmp(argv[0], "camera");     /* a speed camera alert */
    hint->arrow = hint->camera ? 0 : (int)strtol(argv[0], &at, 10);
    if (hint->camera)
        at = "";
    if (*at == '@') {                              /* ARROW@EXIT[:ANGLE]: a roundabout exit */
        hint->exit = (int)strtol(at + 1, &at, 10);
        hint->exit_angle = *at == ':' ? (int)strtol(at + 1, 0, 10) : pn_arrow_angle(hint->arrow);
    }
    snprintf(hint->distance, sizeof hint->distance, "%s", argv[1]);
    hint->unit = argv[2];
}

int main(int argc, char **argv)
{
    struct pn_hint hint;
    if (argc == 3 && !strcmp(argv[1], "decode")) {
        static struct pn_session session;
        unsigned char chunk[4096];
        size_t size = (size_t)strtol(argv[2], 0, 10), got;
        pn_session_init(&session);
        while ((got = fread(chunk, 1, size, stdin)) > 0) {
            pn_feed(&session, chunk, (int)got);
            memset(&hint, 0x5a, sizeof hint);   /* the daemon's hint is on the stack: pn_hint must set every field */
            if (pn_hint(&session, &hint))
                printf("%s%s%s %s %s|%s\n", hint.camera ? "camera " : "", pn_arrow_text(hint.arrow), exit_note(&hint),
                       hint.distance, hint.unit, hint.road);
            else
                printf("-\n");
        }
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "media")) {
        static struct pn_session session;
        static char list[PN_LIST_ARGS][PN_LIST_ARG_BYTES];
        struct pn_track track;
        unsigned char chunk[4096];
        size_t size = (size_t)strtol(argv[2], 0, 10), got;
        pn_session_init(&session);
        while ((got = fread(chunk, 1, size, stdin)) > 0) {
            pn_feed(&session, chunk, (int)got);
            if (pn_track(&session, &track)) {
                pn_track_args(&track, list);
                printf("%s %s %s\n", list[0], list[1], list[2]);
            } else {
                printf("-\n");
            }
        }
        pn_track_args(0, list);
        printf("%s %s %s\n", list[0], list[1], list[2]);
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "song")) {     /* song TARGET alone|hint TEXT, "" hides */
        static char out[PN_MAX_ARGS][PN_ARG_BYTES];
        int k, count = pn_song_args(argv[2], argv[4][0] ? argv[4] : 0, !strcmp(argv[3], "hint"), out);
        for (k = 0; k < count; k++)
            printf("%s%s", k ? " " : "", out[k]);
        printf("\n");
        return 0;
    }
    if (argc == 6 && !strcmp(argv[1], "song-text")) { /* song-text TITLE ARTIST ELAPSED TOTAL */
        static struct pn_track track;
        char text[PN_SONG_BYTES];
        snprintf(track.title, sizeof track.title, "%s", argv[2]);
        snprintf(track.artist, sizeof track.artist, "%s", argv[3]);
        pn_song_text(&track, strtol(argv[4], 0, 10), strtol(argv[5], 0, 10), text, sizeof text);
        printf("%s\n", text);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "route")) {
        static struct pn_session session;
        static const char *const whys[] = { "hint", "nothing", "gap", "waiting", "arrived" };
        struct pn_lane_set lanes;
        unsigned char chunk[4096];
        size_t size = (size_t)strtol(argv[2], 0, 10), got;
        int k, a;
        pn_session_init(&session);
        while ((got = fread(chunk, 1, size, stdin)) > 0) {
            pn_feed(&session, chunk, (int)got);
            printf("%s %d ", whys[pn_why(&session)], session.route_state);
            if (session.source_guides >= 0 || session.source_name[0])
                printf("source=%s/%d ", session.source_name, pn_source_without_guidance(&session));
            if (!pn_lanes(&session, &lanes))
                printf("-");
            for (k = 0; pn_lanes(&session, &lanes) && k < lanes.count; k++) {
                const struct pn_lane *lane = &lanes.lanes[k];
                if (lane->has_highlight)
                    printf("%s%d/%d/", k ? ";" : "", lane->status, lane->highlight);
                else
                    printf("%s%d/x/", k ? ";" : "", lane->status);
                for (a = 0; a < lane->angle_count; a++)
                    printf("%s%d", a ? "," : "", lane->angles[a]);
            }
            printf("\n");
        }
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "lanes")) {
        static struct pn_lane_set lanes;
        struct pn_lane_cells cells = { 0, 0 };
        int k, first = 3;
        memset(&lanes, 0, sizeof lanes);
        if (!strncmp(argv[3], "shown=", 6)) {
            char *at = argv[3] + 6;
            cells.cluster = (unsigned)strtoul(at, &at, 16);
            cells.hud = *at == '/' ? (int)strtol(at + 1, 0, 10) : 0;
            first = 4;
        }
        for (k = first; k < argc && strcmp(argv[first], "none") && lanes.count < PN_LANES; k++) {
            struct pn_lane *lane = &lanes.lanes[lanes.count++];
            char *at = argv[k];
            lane->status = (int)strtol(at, &at, 10);
            if (*at == '/' && at[1] != '/') {
                lane->has_highlight = 1;
                lane->highlight = (int)strtol(at + 1, &at, 10);
            } else if (*at == '/') {
                at++;
            }
            while ((*at == '/' || *at == ',') && at[1])
                if (lane->angle_count < PN_LANE_ANGLES)
                    lane->angles[lane->angle_count++] = (int)strtol(at + 1, &at, 10);
                else
                    break;
        }
        return print_args(pn_lane_args(argv[2], lanes.count ? &lanes : 0, &cells, g_args));
    }
    if ((argc == 6 || argc == 7) && !strcmp(argv[1], "show")) {
        if (getenv("PN_HUD_TOP"))                    /* rows the HUD tachometer keeps */
            pn_hud_top = atoi(getenv("PN_HUD_TOP"));
        fill_hint(&hint, argv + 3);
        return print_args(pn_show_args(argv[2], &hint, argc == 7, g_args));
    }
    if ((argc == 2 || argc == 6) && !strcmp(argv[1], "tile")) {   /* tile [ARROW DISTANCE UNIT ROAD] */
        char text[96];
        if (argc == 6) {
            fill_hint(&hint, argv + 2);
            snprintf(hint.road, sizeof hint.road, "%s", argv[5]);
        }
        pn_tile(argc == 6 ? &hint : 0, text, sizeof text);
        fputs(text, stdout);
        pn_tile_info(argc == 6 ? &hint : 0, text, sizeof text);
        printf("info=%s\n", text);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "hide"))
        return print_args(pn_hide_args(argv[2], g_args));
    if ((argc == 13 || argc == 18) && !strcmp(argv[1], "screen")) {
        static struct pn_track track;
        struct pn_view view;
        char text[PN_SCREEN_BYTES];
        view.enabled = (int)strtol(argv[2], 0, 10);
        view.target = argv[3];
        view.age_s = strtol(argv[4], 0, 10);
        view.guidance_messages = (unsigned long)strtol(argv[5], 0, 10);
        view.sent = (unsigned long)strtol(argv[6], 0, 10);
        view.failed = (unsigned long)strtol(argv[7], 0, 10);
        view.last_result = argv[8];
        view.hint = 0;
        view.shown = 0;
        view.lanes = 0;
        view.lanes_on = 1;
        view.song_on = 1;
        view.note = "";
        view.hook = -1;
        view.media = (int)strtol(argv[9], 0, 10);
        snprintf(track.title, sizeof track.title, "%s", argv[10]);
        track.has_index = track.has_count = strtol(argv[11], 0, 10) >= 0;
        track.index = (unsigned long)strtol(argv[11], 0, 10);
        track.count = (unsigned long)strtol(argv[12], 0, 10);
        view.track = track.title[0] ? &track : 0;
        view.playing_messages = 0;
        view.media_error = 0;
        if (argc == 18) {
            fill_hint(&hint, argv + 13);
            snprintf(hint.road, sizeof hint.road, "%s", argv[16]);
            view.hint = &hint;
            view.shown = (int)strtol(argv[17], 0, 10);
        }
        pn_screen(&view, text, sizeof text);
        printf("%s", text);
        return 0;
    }
    printf("usage: core_host decode CHUNK | show TARGET ARROW DISTANCE UNIT [text] | hide TARGET | screen ...\n");
    return 64;
}
