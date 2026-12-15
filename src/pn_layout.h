/* pn_layout.h - the owner's place for the PlayNav hint on the HUD (PlayNav 0.6). */
#ifndef PN_LAYOUT_H
#define PN_LAYOUT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Where the owner put the hint on the HUD (PlayNav 0.6): kept in /var/opt/playnav/layout.conf (outside the plugin
 * folder, so an update keeps it), written by the settings screen's sliders. Applies to the HUD pictures (profiles
 * 6wb-hud and 6wa: the 6WA mirrors its picture onto the HUD), never to the 6WB cluster. The defaults leave the
 * arguments exactly as nbte.nav builds them.
 * digits: the distance and unit drawn as 7-segment digits into the twin picture (the HUD's own texts sit where they
 * like and cannot be moved), the texts left empty; a new distance redraws only the twin picture. */
struct pn_layout {
    int arrow_x, arrow_y;          /* px, +x right, +y down */
    int arrow_size;                /* percent of the table's arrow, around its middle: 60..140 */
    int digits;                    /* 0 the display's texts, 1 our digits */
    int digits_x, digits_y;        /* top left of the digits in the picture */
    int digits_size;               /* their height, px: 8..40 */
};
extern struct pn_layout pn_layout;
void pn_layout_defaults(struct pn_layout *l);
/* One key=value (arrow_x arrow_y arrow_size digits digits_x digits_y digits_size), clamped to its range.
 * Returns 0, or -1 for an unknown key or no number. */
int pn_layout_set(struct pn_layout *l, const char *key, const char *value);
void pn_layout_parse(struct pn_layout *l, const char *text);       /* a whole layout.conf over the defaults */
int pn_layout_format(const struct pn_layout *l, char *out, int capacity);   /* the file text; -1 too small */

#ifdef __cplusplus
}
#endif

#endif
