/* pn_waze.h - the turn banner Waze draws on the CarPlay screen, read off one frame and steadied over many.
 *
 * Waze on an iPhone sends CarPlay no route guidance (RouteGuidanceUpdate parameter 20 is false,
 * pn_source_without_guidance), so the hint has to come from the picture: playnav-qnx waze grabs the head unit's
 * display (pn_screen.h) and gives every frame to pn_waze_read. Two places for the banner, coordinates on the
 * 1440 x 540 screen (scaled to other sizes):
 *   layout 0  Waze full screen: a black card top left (about x 122, y 12, 487 x 167), light ink
 *   layout 1  the CarPlay dashboard: a frosted card top right (about x 880, y 5..55, 542 x 144), light or dark
 * The card can slide sideways while Waze animates; the reader finds its edges itself. Inside it: the turn icon on
 * the left, the distance to its right (the number, then a smaller unit), the street below.
 *
 * Reading: the card's background (the median brightness), ink = clearly brighter (darker) and grey; ink pieces
 * (8-connected) make the icon (the tallest piece on the left) and the glyphs of the two lines. Glyphs are matched
 * against pn_glyphs.h (correlation of 12 x 16 cells, then width/height, height and place on the line). The
 * distance must read as digits, at most one separator and a unit (m km ft mi, Cyrillic м км), or the card does not
 * count: that keeps other cards out. The street picks Latin or Cyrillic for the whole line. The arrow: the ink
 * farthest along the icon from where its stem enters at the bottom is the tip; the way from a point further back
 * to the tip is where it points.
 *
 * Pure: no I/O; static work buffers, one caller at a time.
 */
#ifndef PN_WAZE_H
#define PN_WAZE_H

#include "pn_iap2.h"

enum pn_pixels { PN_PIXELS_BGRX, PN_PIXELS_RGB };   /* QNX screen RGBA8888 is B G R X in memory; PPM is R G B */

struct pn_frame {
    const unsigned char *data;
    int width, height, stride;     /* stride in bytes */
    int pixels;                    /* enum pn_pixels */
};

struct pn_waze_card {
    int found;
    int off_route;                 /* the "back to route" pill instead of a maneuver: found, no arrow, no distance */
    int layout;                    /* 0 full screen, 1 dashboard */
    int arrow;                     /* enum pn_arrow_id; a roundabout's from its exit (see exit) */
    int exit;                      /* the roundabout exit number on the ring icon, 0 for a plain arrow */
    char distance[PN_DISTANCE_BYTES];   /* "300", "1.2": a comma becomes a dot */
    const char *unit;              /* "m", "km", "ft", "mi" */
    char road[PN_TEXT_BYTES];      /* "" when not read with confidence */
    int distance_score, road_score;     /* mean glyph score, per cent */
    int x, y, width, height;       /* the card on the frame */
};

/* 1 and the card when the frame shows a Waze turn banner, else 0 (card->found = 0). */
int pn_waze_read(const struct pn_frame *frame, struct pn_waze_card *card);

/* The alert card Waze puts at the bottom left (both layouts): a dark grey card, a title ("Камера швидкості",
 * "Speed camera"), the distance below it ("За 350 м", "In 350 m"), the alert's icon at the top right and a wide
 * blue close button ("Закрити") under it all. Found from the button (iOS blue 69 153 245, about 376 x 67 at
 * 1440 x 540; the card above it about 90 high), so the dock or a cropped capture can move it sideways.
 * camera: the icon is the speed camera's (white outline, light blue body, a saturated blue lens and a black dial
 * with a gauge); other alerts are not told apart yet and count as found = 0. Sizes go with the frame's height:
 * a capture of a resized window keeps 540 rows to the same scale, its width does not. */
struct pn_waze_alert {
    int found;                     /* a speed camera alert with a distance read */
    char distance[PN_DISTANCE_BYTES];
    const char *unit;
    int distance_score;
    int x, y, width, height;       /* the card on the frame (above the button) */
};

int pn_waze_alert_read(const struct pn_frame *frame, struct pn_waze_alert *alert);

/* The camera on the displays: a read alert counts at once (the button and the icon do not come by chance) and
 * holds PN_WAZE_ALERT_HOLD ms after its last frame, keeping its last distance. It takes the place of the turn
 * hint while there is none or the turn is farther than PN_WAZE_CAMERA_FIRST_M metres: a close turn comes first.
 * 1 and *out = the camera hint (camera = 1, distance and unit of the alert), 0 when the turn (or nothing) stays. */
#define PN_WAZE_ALERT_HOLD 2500
#define PN_WAZE_CAMERA_FIRST_M 300

struct pn_waze_alert_hold {
    int active;
    char distance[PN_DISTANCE_BYTES];
    const char *unit;
    long last_seen_ms;
};

int pn_waze_camera(struct pn_waze_alert_hold *hold, const struct pn_waze_alert *alert, long now_ms,
                   const struct pn_hint *turn, struct pn_hint *out);

/* A distance as the reader wrote it ("350" m, "1,2" km, "0.3" mi, "800" ft) in whole metres; -1 unreadable. */
long pn_waze_metres(const char *distance, const char *unit);

/* Steadies the cards of a frame sequence: a new arrow counts after PN_WAZE_CONFIRM frames in a row, the distance
 * follows at once, a new street after two frames in a row (an empty one never replaces a street), and the hint
 * stays PN_WAZE_HOLD_MS through frames without a card (a popup, an animation). */
#define PN_WAZE_CONFIRM 2
#define PN_WAZE_HOLD_MS 4000

struct pn_waze_tracker {
    int active;
    struct pn_hint hint;
    long last_seen_ms;
    int candidate_arrow, candidate_count;
    char candidate_road[PN_TEXT_BYTES];
    int candidate_road_count;
    int off_route;                 /* the pill confirmed: off the route, no hint; until a card or the hold ends */
    int off_route_count;
};

void pn_waze_tracker_init(struct pn_waze_tracker *tracker);

/* Takes the card of the frame grabbed at now_ms (found = 0 for none). 1 and the hint to show, or 0;
 * tracker->off_route says when 0 is because the driver left the route. */
int pn_waze_track(struct pn_waze_tracker *tracker, const struct pn_waze_card *card, long now_ms,
                  struct pn_hint *hint);

#endif
