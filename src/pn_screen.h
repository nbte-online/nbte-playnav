/* pn_screen.h - frames of the head unit's screen for pn_waze.c: libscreen's display capture on QNX, and PPM files
 * (P6) for tests, offline reading and collecting real frames on a car.
 *
 * libscreen (Screen Graphics Subsystem, QNX 6.6 style API in the firmware's libscreen.so.1) is opened with dlopen:
 * the binary still starts where it is missing. A display manager context may read any display
 * (screen_read_display) into a pixmap buffer the caller can read; the buffer is BGRX. Each libscreen call runs
 * under alarm(PN_SCREEN_WATCHDOG_S): a call that hangs ends the process (SIGALRM default), so run the capture in a
 * process of its own (playnav-qnx waze).
 */
#ifndef PN_SCREEN_H
#define PN_SCREEN_H

#include "pn_waze.h"

#define PN_SCREEN_WATCHDOG_S 10
#define PN_PPM_MAX (1920 * 1080 * 3)

/* Open libscreen and the largest display: 0, or -1 with the reason in `why`. */
int pn_screen_open(char *why, size_t capacity);
/* The display now, in the frame (valid until the next grab): 0, or -1. */
int pn_screen_grab(struct pn_frame *frame);

/* A binary PPM file into the frame (one static buffer, valid until the next load): 0, or -1. */
int pn_ppm_load(const char *path, struct pn_frame *frame);
/* The frame (or the part x, y, width, height of it) as a binary PPM file, through path.tmp: 0, or -1. */
int pn_ppm_save(const char *path, const struct pn_frame *frame, int x, int y, int width, int height);

/* The frame scaled down by `shrink` (every shrink-th pixel) as a PPM file in base64, through path.tmp: a text file,
 * so App Installer can hand it to the Diag page (it serves *.txt, not pictures). The first line says how to decode
 * it. 0, or -1. */
int pn_ppm_save_text(const char *path, const struct pn_frame *frame, int shrink);

#endif
