/* pn_list.h - the track a phone plays as the instrument cluster's media list: KIList messages for sdk/native/hudsend
 * in host mode ("INST:FKT:OP:HEX" arguments after "-H ca@102"), built by the SDK's nbte_kilist.h.
 *
 * The C twin of sdk/nbte/kilist.py track_messages; a host test compares the arguments byte for byte.
 * Pure: no I/O.
 */
#ifndef PN_LIST_H
#define PN_LIST_H

#include "nbte_kilist.h"
#include "pn_iap2.h"

#define PN_LIST_ARGS NBTE_KILIST_ARGS
#define PN_LIST_ARG_BYTES NBTE_KILIST_ARG_BYTES
#define PN_LIST_HOST NBTE_KILIST_HOST

/* Fills out with the three arguments for the track, or for giving the area back to the dials (track 0). */
void pn_track_args(const struct pn_track *track, char out[PN_LIST_ARGS][PN_LIST_ARG_BYTES]);

/* "3/12", or "" when the phone gave no usable place in the queue. */
void pn_place(const struct pn_track *track, char *out, size_t capacity);

#endif
