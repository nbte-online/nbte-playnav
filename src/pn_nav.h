/* pn_nav.h - a nav hint as HUDTerminal messages for sdk/native/hudsend ("INST:FKT:HEX" arguments), and the screen text.
 *
 * The C twin of sdk/nbte/nav.py show_messages / hide_messages; the tables come from it (pn_arrows.h) and a
 * host test compares the arguments byte for byte. Distance and unit are the phone's UTF-8 in the display's
 * encoding (ISO-8859-15 on the 6WB, '?' where it has no letter; UTF-16BE on the 6WA), as nav.py sends them.
 * Also the lane row (PlayNav 0.3, not in nav.py): small arrows in the 6WB lane strip. Pure: no I/O.
 */
#ifndef PN_NAV_H
#define PN_NAV_H

#include "pn_iap2.h"
#include "pn_list.h"

#define PN_ARG_BYTES 300           /* longest: a 32-character UTF-16 text with surrogates, 133 data bytes */
#define PN_MAX_ARGS  40
#define PN_SCREEN_BYTES 512

/* Fills out with the arguments; returns their count, or -1 for an unknown target.
 * text_only: just the distance and unit texts, for a hint whose arrow is on the display already. */
int pn_show_args(const char *target, const struct pn_hint *hint, int text_only, char out[][PN_ARG_BYTES]);
int pn_hide_args(const char *target, char out[][PN_ARG_BYTES]);

/* The lane row in the 6WB lane strip (handles 0x23/0x24) of the target's cluster, or its hide (lanes 0).
 * Returns the argument count: 0 when the target has no 6WB cluster (hud, 6wa), -1 for an unknown target.
 * Unconfirmed on a car: the strip's size is not known, so the arrows are drawn small from its top left corner. */
int pn_lane_args(const char *target, const struct pn_lane_set *lanes, char out[][PN_ARG_BYTES]);

const char *pn_arrow_text(int arrow);              /* "slight left" */

/* The lane row as text, left to right: '*' preferred, 'o' good, '.' not good; "" without lanes. */
void pn_lane_text(const struct pn_lane_set *lanes, char *out, size_t capacity);

struct pn_view {
    int enabled;
    const char *target;
    const struct pn_hint *hint;    /* decoded from the phone now, or 0 */
    int shown;                     /* a hint is on the displays */
    long age_s;                    /* since the last bytes from the phone; -1 never */
    unsigned long guidance_messages;
    unsigned long sent, failed;
    const char *last_result;       /* "" before the first send */
    int media;                     /* the media list is switched on */
    const struct pn_track *track;  /* the track the phone plays now, or 0 */
    const struct pn_lane_set *lanes;   /* the lane row now, or 0 */
    const char *note;              /* why the hint is held or hidden ("rerouting", "BMW nav"), or "" */
    int hook;                      /* the iAP2 hook: 1 on, 0 off, -1 not known */
};

/* The seven lines the PlayNav screen shows, each at most 33 characters (the width of a screen row). */
void pn_screen(const struct pn_view *view, char *out, size_t capacity);

#endif
