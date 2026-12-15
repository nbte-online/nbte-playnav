/* waze_host.c - host test driver of pn_waze.c (tests/test_waze.py).
 *
 *   waze_host read < frame.ppm          the card of one binary PPM (P6) frame:
 *                                       "card LAYOUT ARROW[@exitN] DISTANCE UNIT|ROAD|", "off-route LAYOUT"
 *                                       or "none"
 *   waze_host alert < frame.ppm         the speed camera alert of one frame: "camera DISTANCE UNIT SCORE" or "none"
 *   waze_host camera < lines            the camera hold: each line "MS ALERT TURN" with ALERT "DISTANCE UNIT" or
 *                                       "-" and TURN "DISTANCE UNIT" or "-"; prints "camera DISTANCE UNIT" or "-"
 *   waze_host metres DISTANCE UNIT      pn_waze_metres
 *   waze_host track < lines             tracker: each line "MS -" (no card), "MS off-route" (the pill) or
 *                                       "MS ARROW DISTANCE UNIT ROAD..."; prints "ARROW DISTANCE UNIT|ROAD|",
 *                                       "off-route" or "-" after each line
 */
#include "pn_waze.h"

static const char *const arrows[] = { "straight", "slight_right", "right", "slight_left", "left", "uturn" };

static int read_ppm(struct pn_frame *frame)
{
    static unsigned char data[3840 * 2160 * 3];   /* retina captures of a resized simulator window */
    char magic[3] = "";
    int width, height, top;
    if (scanf("%2s %d %d %d", magic, &width, &height, &top) != 4 || strcmp(magic, "P6") || top != 255
            || width * height * 3 > (int)sizeof data)
        return 0;
    getchar();
    if (fread(data, 3, (size_t)(width * height), stdin) != (size_t)(width * height))
        return 0;
    frame->data = data, frame->width = width, frame->height = height, frame->stride = width * 3;
    frame->pixels = PN_PIXELS_RGB;
    return 1;
}

static int track(void)
{
    static struct pn_waze_tracker tracker;
    char line[256];
    pn_waze_tracker_init(&tracker);
    while (fgets(line, sizeof line, stdin)) {
        struct pn_waze_card card;
        struct pn_hint hint;
        char arrow[16] = "-", unit[8] = "", road[64] = "";
        long ms = 0;
        int k;
        memset(&card, 0, sizeof card);
        if (sscanf(line, "%ld %15s %15s %7s %63[^\n]", &ms, arrow, card.distance, unit, road) >= 2
                && !strcmp(arrow, "off-route"))
            card.found = card.off_route = 1;
        else if (sscanf(line, "%ld %15s %15s %7s %63[^\n]", &ms, arrow, card.distance, unit, road) >= 2
                && strcmp(arrow, "-")) {
            card.found = 1;
            for (k = 0; k < 6; k++)
                if (!strcmp(arrow, arrows[k]))
                    card.arrow = k;
            card.unit = !strcmp(unit, "km") ? "km" : "m";
            snprintf(card.road, sizeof card.road, "%s", road);
        }
        if (pn_waze_track(&tracker, &card, ms, &hint))
            printf("%s %s %s|%s|\n", arrows[hint.arrow], hint.distance, hint.unit, hint.road);
        else
            printf("%s\n", tracker.off_route ? "off-route" : "-");
    }
    return 0;
}

static int camera(void)
{
    struct pn_waze_alert_hold hold;
    char line[256];
    memset(&hold, 0, sizeof hold);
    while (fgets(line, sizeof line, stdin)) {
        struct pn_waze_alert alert;
        struct pn_hint turn, out;
        char words[4][16] = { "", "", "", "" };
        long ms = 0;
        int n = sscanf(line, "%ld %15s %15s %15s %15s", &ms, words[0], words[1], words[2], words[3]), k = 0;
        memset(&alert, 0, sizeof alert);
        memset(&turn, 0, sizeof turn);
        if (n >= 2 && strcmp(words[0], "-")) {
            alert.found = 1;
            snprintf(alert.distance, sizeof alert.distance, "%s", words[0]);
            alert.unit = !strcmp(words[1], "km") ? "km" : "m";
            k = 2;
        } else
            k = 1;
        if (n - 1 > k && strcmp(words[k], "-")) {
            snprintf(turn.distance, sizeof turn.distance, "%s", words[k]);
            turn.unit = !strcmp(words[k + 1], "km") ? "km" : "m";
        }
        if (pn_waze_camera(&hold, &alert, ms, turn.unit ? &turn : 0, &out))
            printf("camera %s %s\n", out.distance, out.unit);
        else
            printf("-\n");
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "metres")) {
        printf("%ld\n", pn_waze_metres(argv[2], argv[3]));
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "camera"))
        return camera();
    struct pn_frame frame;
    struct pn_waze_card card;
    if (argc == 2 && !strcmp(argv[1], "track"))
        return track();
    if (argc == 2 && !strcmp(argv[1], "alert")) {
        struct pn_waze_alert alert;
        if (!read_ppm(&frame))
            return 64;
        if (pn_waze_alert_read(&frame, &alert))
            printf("camera %s %s %d\n", alert.distance, alert.unit, alert.distance_score);
        else
            printf("none\n");
        return 0;
    }
    if (argc != 2 || strcmp(argv[1], "read") || !read_ppm(&frame))
        return 64;
    if (pn_waze_read(&frame, &card) && card.off_route)
        printf("off-route %d\n", card.layout);
    else if (card.found)
        printf("card %d %s%s%.0d %s %s|%s| %d %d\n", card.layout, arrows[card.arrow], card.exit ? "@exit" : "",
               card.exit, card.distance, card.unit, card.road, card.distance_score, card.road_score);
    else
        printf("none\n");
    return 0;
}
