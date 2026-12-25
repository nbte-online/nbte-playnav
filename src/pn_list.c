/* pn_list.c - see pn_list.h. */
#include "pn_list.h"

void pn_place(const struct pn_track *track, char *out, size_t capacity)
{
    out[0] = 0;
    if (track->has_index && track->has_count && track->count && track->index < track->count)
        snprintf(out, capacity, "%lu/%lu", track->index + 1, track->count);
}

void pn_track_args(const struct pn_track *track, char out[PN_LIST_ARGS][PN_LIST_ARG_BYTES])
{
    struct nbte_kilist list = { 0 };
    char place[32] = "", subtitle[PN_TITLE_BYTES + 40];
    int rows = 0;
    list.line = 4;
    if (track && (track->previous[0] || track->following[0])) {
        pn_place(track, place, sizeof place);
        list.title = place;
        list.view = NBTE_KILIST_LIST;
        list.level = NBTE_KILIST_NO_LEVEL;
        if (track->previous[0])
            list.rows[rows++] = track->previous;
        list.rows[rows++] = track->title;
        list.cursor = rows;
        if (track->following[0])
            list.rows[rows++] = track->following;
    } else if (track) {
        pn_place(track, place, sizeof place);
        snprintf(subtitle, sizeof subtitle, "%s%s%s", place, place[0] && track->artist[0] ? " " : "", track->artist);
        list.title = track->title;
        list.subtitle = subtitle;
        list.view = NBTE_KILIST_TITLE;
        list.line = 0;
    }
    nbte_kilist_args(&list, out);
}
