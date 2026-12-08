/* pn_nav.h - a nav hint as HUDTerminal messages for apps/hudsend ("INST:FKT:HEX" arguments), and the screen text.
 *
 * The C twin of sdk/nbte/nav.py show_messages / hide_messages; the tables come from it (pn_arrows.h) and a
 * host test compares the arguments byte for byte. Distance and unit are sent as plain ASCII (the phone's digits);
 * any other byte becomes '?'. Pure: no I/O.
 */
#ifndef PN_NAV_H
#define PN_NAV_H

#include "pn_iap2.h"
#include "pn_list.h"

#define PN_ARG_BYTES 128           /* longest: an 11-point polygon, 50 data bytes */
#define PN_MAX_ARGS  40
#define PN_SCREEN_BYTES 512

/* Fills out with the arguments; returns their count, or -1 for an unknown target.
 * text_only: just the distance and unit texts, for a hint whose arrow is on the display already. */
int pn_show_args(const char *target, const struct pn_hint *hint, int text_only, char out[][PN_ARG_BYTES]);
int pn_hide_args(const char *target, char out[][PN_ARG_BYTES]);

const char *pn_arrow_text(int arrow);              /* "slight left" */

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
};

/* The seven lines the PlayNav screen shows, each at most 33 characters (the width of a screen row). */
void pn_screen(const struct pn_view *view, char *out, size_t capacity);

#endif
