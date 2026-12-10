/* pn_list.h - the track a phone plays as the instrument cluster's media list: KIList messages for sdk/native/hudsend
 * in host mode ("INST:FKT:OP:HEX" arguments after "-H ca@102").
 *
 * The C twin of sdk/nbte/kilist.py track_messages; a host test compares the arguments byte for byte.
 * Texts go out as UTF-16BE, at most 25 units; a byte that is not UTF-8 becomes U+FFFD. Pure: no I/O.
 */
#ifndef PN_LIST_H
#define PN_LIST_H

#include "pn_iap2.h"

#define PN_LIST_ARGS 3             /* Info, Content, Position: the cluster takes the set on the last one */
#define PN_LIST_ARG_BYTES 420      /* longest: Content with three full rows, 185 data bytes */
#define PN_LIST_HOST "ca@102"      /* FBlock KombiMiscFkts hosted here, sent to the cluster's node */

/* Fills out with the three arguments for the track, or for giving the area back to the dials (track 0). */
void pn_track_args(const struct pn_track *track, char out[PN_LIST_ARGS][PN_LIST_ARG_BYTES]);

/* "3/12", or "" when the phone gave no usable place in the queue. */
void pn_place(const struct pn_track *track, char *out, size_t capacity);

#endif
