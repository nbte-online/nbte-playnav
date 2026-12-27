/* pn_iap2.h - iAP2 route guidance (what an iPhone sends during CarPlay turn-by-turn) decoded into a nav hint.
 *
 * The C twin of sdk/nbte/iap2.py; a host test feeds both the same byte streams and compares the hints.
 * Framing: link packet FF 5A, u16 length, control, sequence, acknowledge, session, header checksum, payload,
 * payload checksum (a checksum makes the byte sum zero). Control session message: 40 40, u16 length, u16 id,
 * then parameters (u16 length with its 4 header bytes, u16 id, data).
 *
 * Beyond the Python twin (PlayNav 0.3): the route state, why there is no hint (pn_why), and the lane sets of
 * LaneGuidanceInformation (0x5204) with the lane row the phone shows now (pn_lanes). pn_hint stays the twin's.
 *
 * Also the now playing update (current track and its place in the play queue) for the media list (pn_list.h).
 * Message and parameter numbers are second-hand (docs/carplay-nav.md, docs/media-list-carplay-cluster.md): not yet
 * confirmed on a recorded session.
 * Pure: no I/O, no allocation.
 */
#ifndef PN_IAP2_H
#define PN_IAP2_H

#include "qnxmini.h"

#define PN_PENDING_BYTES 4096      /* a link packet longer than this is skipped as damage */
#define PN_MANEUVERS     32        /* maneuvers remembered; the oldest gives way */
#define PN_TEXT_BYTES    48
#define PN_DISTANCE_BYTES 16
#define PN_TITLE_BYTES   104       /* 25 characters of UTF-8 and the NUL */
#define PN_TITLES        16        /* played titles remembered by queue index; the oldest gives way */
#define PN_LANE_SETS     8         /* lane sets remembered by index; the oldest gives way */
#define PN_LANES         8         /* lanes of one set, left to right */
#define PN_LANE_ANGLES   4
#define PN_PARAMS_BYTES  96        /* a maneuver's parameters in short, for the record of maneuvers without an arrow */

/* RouteGuidanceUpdate route state (iAP2): -1 not sent yet */
enum pn_route_state { PN_NO_ROUTE_SET, PN_ROUTE_SET, PN_ARRIVED, PN_LOADING, PN_LOCATING, PN_REROUTING,
                      PN_PROCEED_TO_ROUTE };
/* Lane status (iAP2 LaneInformation) */
enum pn_lane_status { PN_LANE_NOT_GOOD, PN_LANE_GOOD, PN_LANE_PREFERRED };
/* Why pn_hint has nothing, or PN_WHY_HINT when it has one */
enum pn_why { PN_WHY_HINT, PN_WHY_NOTHING, PN_WHY_GAP, PN_WHY_WAITING, PN_WHY_ARRIVED };

#include "pn_arrow_ids.h"

struct pn_maneuver {
    int used;
    unsigned index;
    int has_type, type;
    int has_angle, exit_angle;     /* degrees clockwise from straight ahead */
    int left_traffic;              /* the phone says cars drive on the left here: a U-turn goes right */
    char road[PN_TEXT_BYTES];      /* road after the maneuver */
    char description[PN_TEXT_BYTES];   /* the phone's sentence for it ("Turn right onto ..."), "" not sent */
    char between[PN_DISTANCE_BYTES];   /* distance from the maneuver before it: the phone's text, "" not sent */
    int between_unit;              /* its unit as DISTANCE_TO_MANEUVER_UNIT, -1 not sent */
    char params[PN_PARAMS_BYTES];  /* its last ManeuverUpdate: "id=hex" for numbers, "id:Nb" for longer (texts) */
};

struct pn_hint {
    int arrow;                     /* enum pn_arrow_id */
    char distance[PN_DISTANCE_BYTES];   /* the phone's own text, e.g. "150" or "1.2" */
    const char *unit;              /* "km", "mi", "m", "yd", "ft" */
    char road[PN_TEXT_BYTES];
    int exit;                      /* roundabout exit number (1 = the first), 0: not a roundabout */
    int exit_angle;                /* roundabout: degrees clockwise from straight ahead to the exit road */
    int camera;                    /* a speed camera ahead (Waze's alert): the distance is the camera's, the
                                      picture a camera; arrow and exit are not drawn */
};

struct pn_lane {
    int position, status;          /* enum pn_lane_status */
    int angle_count;
    int angles[PN_LANE_ANGLES];    /* degrees clockwise from straight ahead */
    int has_highlight, highlight;  /* the angle to take in this lane */
};

struct pn_lane_set {
    int used;
    unsigned index;
    int count;
    struct pn_lane lanes[PN_LANES];   /* sorted by position */
};

struct pn_title {
    int used;
    unsigned long index;           /* place in the play queue */
    char text[PN_TITLE_BYTES];
};

/* The track the phone plays; previous and following are its neighbours in the queue when known, else "". */
struct pn_track {
    char title[PN_TITLE_BYTES], artist[PN_TITLE_BYTES];
    int has_index, has_count;
    unsigned long index, count;
    char previous[PN_TITLE_BYTES], following[PN_TITLE_BYTES];
};

struct pn_session {
    unsigned char pending[PN_PENDING_BYTES];
    int pending_length;
    int have_list;                 /* the phone named a current maneuver */
    unsigned current;              /* its index */
    int has_next;                  /* the list names a maneuver after the current one */
    unsigned next;                 /* its index */
    int unit;                      /* -1 unknown */
    char distance[PN_DISTANCE_BYTES];
    char current_road[PN_TEXT_BYTES];  /* the road the car is on, "" not sent */
    struct pn_maneuver maneuvers[PN_MANEUVERS];
    int next_slot;
    int route_seen;                /* a route guidance update came in this session */
    int route_state;               /* enum pn_route_state, -1 not sent */
    int has_lane_index, lane_showing;
    unsigned lane_index;           /* the lane set the phone shows now */
    struct pn_lane_set lane_sets[PN_LANE_SETS];
    int next_lane_set;
    int has_held;                  /* the last lane row shown, kept until the maneuver it belongs to is passed */
    unsigned held_for;             /* that maneuver's index (have_list) */
    struct pn_lane_set held;
    char source_name[PN_TEXT_BYTES];   /* the app that guides, e.g. "Waze"; "" not sent */
    int source_guides;             /* -1 not sent, 0 the app sends no maneuvers (Waze on iOS), 1 it does */
    unsigned long syncs;           /* link resynchronisations: each one starts a new session */
    unsigned long packets;         /* link packets with correct checksums */
    unsigned long guidance_messages;
    /* now playing: the phone names only the current track, so its neighbours are known once they were played */
    char title[PN_TITLE_BYTES], artist[PN_TITLE_BYTES];
    int status;                    /* -1 unknown, 0 stopped */
    int has_index, has_count;
    unsigned long index, count;
    struct pn_title titles[PN_TITLES];
    int next_title;
    unsigned long playing_messages;
};

void pn_session_init(struct pn_session *session);

/* Takes phone-to-accessory bytes in any pieces. */
void pn_feed(struct pn_session *session, const unsigned char *data, int length);

#define PN_START_ROUTE  11        /* iAP2 maneuver type "start route": the marker at the start of a new route */
#define PN_START_SKIP_M 30        /* a start marker this close (metres) gives way to the maneuver after it */

/* 1 and the hint to show now, or 0: nothing to show or the current maneuver is not known yet. Never guessed. */
int pn_hint(const struct pn_session *session, struct pn_hint *hint);

/* Why pn_hint gives nothing now: arrived (hide at once), gap (no maneuver list, or a route state between two
 * routes: loading, locating, rerouting, no route), waiting (the current maneuver is named but not described yet),
 * nothing (no route guidance at all). PN_WHY_HINT when pn_hint has a hint and the route is not finished. */
int pn_why(const struct pn_session *session);

/* 1 and the lane row for the maneuver ahead (a copy of its set), or 0: none or not known yet. A row the phone hides
 * again before the turn stays until the current maneuver changes. */
int pn_lanes(const struct pn_session *session, struct pn_lane_set *lanes);

/* 1 and the track to show now, or 0: nothing plays or the title is not known. Never guessed. */
int pn_track(const struct pn_session *session, struct pn_track *track);

/* 1 when the guiding app said it sends no turn-by-turn data (RouteGuidanceUpdate parameter 20 is false, as
 * Waze does): the hint then has to come from the CarPlay picture (pn_screen.h). */
int pn_source_without_guidance(const struct pn_session *session);

int pn_arrow_of(int type, int has_angle, int exit_angle, int left_traffic);

/* 1 when the arrow of an iAP2 maneuver type is the maneuver's own (a turn, a fork, an arrival...), 0 when
 * pn_arrow_of goes by the angle or a guess (a ramp, a ferry, a type not seen yet): those are worth recording. */
int pn_arrow_known(int type);

/* A short English name of an iAP2 maneuver type ("off ramp"), "?" beyond the list. */
const char *pn_maneuver_name(int type);

/* 1 and a line about the current maneuver when its arrow only stands in (pn_arrow_known is 0): type, name, angle
 * and parameters, never its texts (road names say where the car is). 0 otherwise. */
int pn_unknown_maneuver(const struct pn_session *session, int *type, char *out, size_t capacity);

/* The roundabout exit number of an iAP2 maneuver type (RoundaboutExit1..19 = 28..46), else 0. */
int pn_exit_of(int type);

/* Degrees clockwise from straight ahead that an arrow stands for (straight 0, right 90, U-turn 180): the roundabout
 * picture's exit when the phone gives no angle. In enum pn_arrow_id order. */
static inline int pn_arrow_angle(int arrow)
{
    static const int angles[] = { 0, 45, 90, -45, -90, 180, 135, -135, 45, -45, 45, -45, 90, -90, 0, 180, 0, 0, 0 };
    return arrow >= 0 && arrow < (int)(sizeof angles / sizeof angles[0]) ? angles[arrow] : 0;
}

#endif
