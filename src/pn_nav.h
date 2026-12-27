/* pn_nav.h - a nav hint as HUDTerminal messages for sdk/native/hudsend ("INST:FKT:HEX" arguments), and the screen text.
 *
 * The C twin of sdk/nbte/nav.py show_messages / hide_messages; the tables come from it (pn_arrows.h) and a
 * host test compares the arguments byte for byte. Texts are the phone's UTF-8 as UTF-16BE (on the 6WB only what its
 * font draws, Cyrillic included; see font_text in nav.py), as nav.py sends them.
 * Also the lane row (PlayNav 0.3, not in nav.py): the lane arrows of nbte.nav_arrows LANES in the 6WB lane
 * cells of cluster and HUD. Pure: no I/O.
 */
#ifndef PN_NAV_H
#define PN_NAV_H

#include "pn_iap2.h"
#include "pn_list.h"
#include "pn_layout.h"

#define PN_ARG_BYTES 300           /* longest: a 32-character UTF-16 text with surrogates, 133 data bytes */
#define PN_MAX_ARGS  160         /* the digits add a polygon per segment, the roundabout twelve ring quads */
#define PN_SCREEN_BYTES 512


/* Fills out with the arguments; returns their count, or -1 for an unknown target.
 * text_only: update only the text fields, for a hint whose arrow is on the display already. */
/* Rows at the top of the 6WB HUD picture kept by the HUD tachometer (its thin rpm strip in the twin picture) while
 * a hint shows: 0 = the whole picture is ours. With rows kept and our digits off, the arrow is drawn smaller and lower
 * in the plane, and the twin picture (the strip) is left alone. */
extern int pn_hud_top;
extern int pn_street;
/* Street handle, 0 for no known field, -1 for an invalid target. */
int pn_target_street(const char *name);
int pn_show_args(const char *target, const struct pn_hint *hint, int text_only, char out[][PN_ARG_BYTES]);
int pn_hide_args(const char *target, char out[][PN_ARG_BYTES]);

/* The playing track on the 6WB HUD, in the nav area's street line: its text, or its removal (text 0). with_hint: an
 * arrow is on the displays, only the line changes; else the picture, the distance and the unit are emptied and the
 * area is shown (or hidden with the line). 0 arguments when the target has no 6WB HUD, -1 for no such target. */
int pn_song_args(const char *target, const char *text, int with_hint, char out[][PN_ARG_BYTES]);

/* What the line says `elapsed` seconds into the `total` it is shown: "title - artist" when both fit the HUD
 * (PN_SONG_ROOM characters), else the title for the first half and the artist for the second. */
#define PN_SONG_ROOM 24
#define PN_SONG_BYTES 128
void pn_song_text(const struct pn_track *track, long elapsed, long total, char *out, size_t capacity);

/* The lane row in the 6WB lane cells (handles 0x23/0x24) of the target's cluster and HUD, or its hide (lanes 0).
 * cells: what is on the displays now (all 0 at start); updated to what the arguments leave there, so keep the old
 * value when they are not taken. Returns the argument count: 0 when the target has neither (6wa), -1 for an unknown
 * target. The cells' sizes and the HUD's y offset are measurements from another car, not from ours yet. */
struct pn_lane_cells {
    unsigned cluster;              /* the cluster's lane cell shown now (0x23 or 0x24), 0 none */
    int hud;                       /* the HUD's lane cell (0x24) is shown */
};
int pn_lane_args(const char *target, const struct pn_lane_set *lanes, struct pn_lane_cells *cells,
                 char out[][PN_ARG_BYTES]);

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
    unsigned long playing_messages;    /* now playing updates read from the phone */
    int media_error;               /* the last media list was not sent: hudsend's exit code, -1 did not run; 0 sent */
    const struct pn_lane_set *lanes;   /* the lane row now, or 0 */
    int lanes_on;                  /* the lane row is switched on */
    int song_on;                   /* the track on the HUD is switched on */
    const char *note;              /* why the hint is held or hidden ("rerouting", "BMW nav"), or "" */
    int hook;                      /* the iAP2 hook: 1 on, 0 off, -1 not known */
    int reconnect;                 /* the hook went in after the iAP2 process started: reconnect the phone */
};

/* The main-menu tile (PlayNav 0.7): two lines, "<picture>\n<text>\n". picture: an arrow name of pn_arrows.h,
 * "roundabout", "camera" or "none" (no hint); text: "<distance> <unit>  <road>" in UTF-8 (the plugin shows it as a
 * UTF-16 string, Cyrillic too), at most PN_TILE_ROOM characters, or "No route" without a hint. */
#define PN_TILE_ROOM 20
#define PN_TILE_BYTES 128              /* tile.txt: a picture name and 20 characters of UTF-8 */
void pn_tile(const struct pn_hint *hint, char *out, size_t capacity);

/* The live line of PlayNav's tile on App Installer's Home (nbte_tileinfo.h): "<distance> <unit>  <road>" in UTF-8,
 * "" without a hint (the line is cleared then). */
void pn_tile_info(const struct pn_hint *hint, char *out, size_t capacity);

/* The seven lines the PlayNav screen shows, each at most 33 characters (the width of a screen row). */
void pn_screen(const struct pn_view *view, char *out, size_t capacity);

#endif
