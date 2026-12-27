/* pn_nav.c - see pn_nav.h. */
#include "pn_nav.h"
#include "pn_arrows.h"

#define SET_VISIBILITY    0x204
#define SWITCH_VISIBILITY 0x20E
#define TEXTAREA_SET_TEXT 0x210
#define LINE_WIDTH        0x219       /* no effect on the 6WB; kept in the arrow sequence of nbte.nav */
#define FILL_COLOR        0x21B
#define IMAGE_ADD_POLYGON 0x21D
#define REMOVE_ALL_ITEMS  0x220

#define WHITE      4               /* FillColor palette index */
#define GREY       3
#define FILLED     3               /* ImageAddPolygon style */
#define TEXT_LIMIT 32              /* TextareaSetText characters */
#define UNIT_LIMIT 8

struct builder {
    const struct pn_profile *profile;
    char (*out)[PN_ARG_BYTES];
    int count;
};

static void put16(unsigned char **at, unsigned value)
{
    *(*at)++ = (unsigned char)(value >> 8);
    *(*at)++ = (unsigned char)value;
}

static void add(struct builder *b, unsigned function, const unsigned char *data, int length)
{
    char *arg;
    int n, i;
    if (b->count >= PN_MAX_ARGS)     /* no picture gets here; a lost message is better than one written past the end */
        return;
    arg = b->out[b->count++];
    n = snprintf(arg, PN_ARG_BYTES, "%x:%x:", (unsigned)b->profile->instance, function);
    for (i = 0; i < length; i++)
        n += snprintf(arg + n, (size_t)(PN_ARG_BYTES - n), "%02x", (unsigned)data[i]);
}

static void add_visibility(struct builder *b, unsigned handle, int on)
{
    unsigned char data[3], *at = data;
    put16(&at, handle);
    *at++ = on ? 1 : 0;
    add(b, SET_VISIBILITY, data, 3);
}

/* One character of UTF-8 text; a byte that does not start a valid sequence is U+FFFD, as Python's "replace". */
static unsigned long next_character(const unsigned char **text)
{
    const unsigned char *at = *text;
    unsigned long c = at[0];
    int more = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0, i;
    if (c < 0x80 || !more || c >= 0xF5) {
        *text = at + 1;
        return c < 0x80 ? c : 0xFFFD;
    }
    c &= 0x3F >> more;
    for (i = 1; i <= more; i++) {
        if ((at[i] & 0xC0) != 0x80) {
            *text = at + 1;
            return 0xFFFD;
        }
        c = c << 6 | (at[i] & 0x3F);
    }
    if ((more == 2 && (c < 0x800 || (c >= 0xD800 && c < 0xE000))) || (more == 3 && (c < 0x10000 || c > 0x10FFFF))) {
        *text = at + 1;
        return 0xFFFD;
    }
    *text = at + more + 1;
    return c;
}

/* The character the 6WB shows for c: itself where its font draws it (pn_wb_glyphs: Cyrillic, Latin, Greek), the
 * Ukrainian apostrophe U+02BC as U+2019, else 0: left out, never '?'. Twin of
 * font_text() in sdk/nbte/nav.py. */
static unsigned long font_char(unsigned long c)
{
    int i;
    for (i = 0; i < PN_WB_GLYPH_RANGES; i++)
        if (c >= pn_wb_glyphs[i][0] && c <= pn_wb_glyphs[i][1])
            return c;
    return c == 0x2BC ? 0x2019 : 0;
}

/* Decimal point, never comma: the 6WB distance font has no comma and the 6WA blanks the whole text. The phone's
 * UTF-8 goes out as UTF-16BE, at most `limit` characters; control characters are left out, and on the 6WB what its
 * font cannot draw (see font_char). */
static void add_text(struct builder *b, unsigned handle, const char *value, int limit)
{
    unsigned char data[3 + 4 * TEXT_LIMIT + 2], *at = data;
    const unsigned char *in = (const unsigned char *)value;
    int i = 0;
    put16(&at, handle);
    *at++ = 0;                                          /* encoding 00: UTF-16BE */
    while (*in && i < limit) {
        unsigned long c = next_character(&in);
        if (c == ',')
            c = '.';
        if (c < 0x20 || c == 0x7F || c == 0xFFFD)
            continue;
        if (b->profile->font && !(c = font_char(c)))
            continue;
        if (c >= 0x10000) {
            put16(&at, (unsigned)(0xD800 + ((c - 0x10000) >> 10)));
            put16(&at, (unsigned)(0xDC00 + ((c - 0x10000) & 0x3FF)));
        } else {
            put16(&at, (unsigned)c);
        }
        i++;
    }
    *at++ = 0;
    *at++ = 0;
    add(b, TEXTAREA_SET_TEXT, data, (int)(at - data));
}

/* ---- the owner's layout ---------------------------------------------------------------------------------------- */

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* The layout applies to the HUD pictures: not to the 6WB cluster (profile 0). */
static int on_hud(const struct pn_profile *p)
{
    return strcmp(p->name, "6wb") != 0;
}

static int is_6wa(const struct pn_profile *p)
{
    return strcmp(p->name, "6wa") == 0;
}

/* A point of the HUD picture kept where it draws: 6wb-hud 120 x 72; the 6WA drops a polygon with x < ~5. The
 * cluster's plane (221 x 158) takes the point as it is. */
static void put_point(unsigned char **at, const struct pn_profile *p, int x, int y)
{
    if (!on_hud(p)) {
        put16(at, (unsigned)x & 0xFFFF);
        put16(at, (unsigned)y & 0xFFFF);
        return;
    }
    if (is_6wa(p)) {
        x = clamp(x, 6, 200);
        y = clamp(y, 0, 120);
    } else {
        x = clamp(x, 0, 120);
        y = clamp(y, 0, 72);
    }
    put16(at, (unsigned)x & 0xFFFF);
    put16(at, (unsigned)y & 0xFFFF);
}

static void add_rect(struct builder *b, unsigned handle, int x0, int y0, int x1, int y1)
{
    unsigned char data[6 + 16], *at = data;
    put16(&at, handle); put16(&at, 0); *at++ = FILLED; *at++ = 4;
    put_point(&at, b->profile, x0, y0);
    put_point(&at, b->profile, x1, y0);
    put_point(&at, b->profile, x1, y1);
    put_point(&at, b->profile, x0, y1);
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
}

static void add_quad(struct builder *b, unsigned handle, const int (*q)[2])
{
    unsigned char data[6 + 16], *at = data;
    int i;
    put16(&at, handle); put16(&at, 0); *at++ = FILLED; *at++ = 4;
    for (i = 0; i < 4; i++)
        put_point(&at, b->profile, q[i][0], q[i][1]);
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
}

/* 7-segment digits and the unit letters (k m f t i y d), one filled rectangle per segment: the 6WB fills a concave
 * polygon's holes, so a digit with a hole cannot be one polygon. Lower case letters sit in the lower part. */
static int glyph_w(int h) { return h * 9 / 16 < 4 ? 4 : h * 9 / 16; }
static int glyph_t(int h) { return h / 8 < 2 ? 2 : h / 8; }
static int glyph_gap(int h) { return h / 6 < 2 ? 2 : h / 6; }

static int glyph(struct builder *b, unsigned handle, unsigned c, int x, int y, int h)
{   /* draws c with its top left at x, y; returns its advance (0 = not drawn) */
    static const char *const segs[10] = { "abcdef", "bc", "abged", "abgcd", "fgbc", "afgcd", "afgedc", "abc",
                                          "abcdefg", "abcdfg" };
    int w = glyph_w(h), t = glyph_t(h), m = h / 2, gap = glyph_gap(h);
    const char *g = 0;
    if (c >= 'A' && c <= 'Z')
        c += 'a' - 'A';
    if (c == ',')
        c = '.';
    if (c >= '0' && c <= '9')
        g = segs[c - '0'];
    else if (c == 'd')
        g = "bcdeg";
    else if (c == 'y')
        g = "bcdfg";
    else if (c == 't')
        g = "defg";
    if (c == '.') {
        add_rect(b, handle, x, y + h - t, x + t, y + h);
        return t + gap;
    }
    if (c == ' ')
        return w / 2 + gap;
    if (c == 'i') {
        add_rect(b, handle, x, y + m - t / 2, x + t, y + h);
        add_rect(b, handle, x, y + m - t / 2 - 2 * t, x + t, y + m - t / 2 - t);
        return t + gap;
    }
    if (c == 'm') {                  /* three stems under a top bar, lower half */
        int top = y + m - t / 2, mw = w + w / 2;
        add_rect(b, handle, x, top, x + mw, top + t);
        add_rect(b, handle, x, top, x + t, y + h);
        add_rect(b, handle, x + mw / 2 - t / 2, top, x + mw / 2 - t / 2 + t, y + h);
        add_rect(b, handle, x + mw - t, top, x + mw, y + h);
        return mw + gap;
    }
    if (c == 'k') {                  /* stem, and two strokes from its middle */
        int up[4][2], down[4][2], mid = y + m + t / 2;
        add_rect(b, handle, x, y, x + t, y + h);
        up[0][0] = x + t; up[0][1] = mid - t; up[1][0] = x + w - t; up[1][1] = y + m - t / 2;
        up[2][0] = x + w; up[2][1] = y + m - t / 2 + t; up[3][0] = x + t; up[3][1] = mid + t / 2;
        down[0][0] = x + t; down[0][1] = mid - t / 2; down[1][0] = x + t + t; down[1][1] = mid - t;
        down[2][0] = x + w; down[2][1] = y + h; down[3][0] = x + w - t - 1; down[3][1] = y + h;
        add_quad(b, handle, (const int (*)[2])up);
        add_quad(b, handle, (const int (*)[2])down);
        return w + gap;
    }
    if (c == 'f')
        g = "aefg";
    if (!g)
        return 0;
    for (; *g; g++)
        switch (*g) {
        case 'a': add_rect(b, handle, x, y, x + w, y + t); break;
        case 'b': add_rect(b, handle, x + w - t, y, x + w, y + m + t / 2); break;
        case 'c': add_rect(b, handle, x + w - t, y + m - t / 2, x + w, y + h); break;
        case 'd': add_rect(b, handle, x, y + h - t, x + w, y + h); break;
        case 'e': add_rect(b, handle, x, y + m - t / 2, x + t, y + h); break;
        case 'f': add_rect(b, handle, x, y, x + t, y + m + t / 2); break;
        case 'g': add_rect(b, handle, x, y + m - t / 2, x + w, y + m - t / 2 + t); break;
        }
    return w + gap;
}

/* The twin picture emptied and the distance + unit drawn into it as digits; then made visible. */
static void add_digits(struct builder *b, const struct pn_hint *hint)
{
    const struct pn_profile *p = b->profile;
    unsigned char data[4], *at;
    const unsigned char *in;
    int x = pn_layout.digits_x, y = pn_layout.digits_y, h = pn_layout.digits_size, i;
    if (is_6wa(p))
        x += 10;                        /* the 6WA's twin picture cuts at x 10: 0 is its visible edge */
    at = data; put16(&at, p->twin);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    at = data; put16(&at, p->twin); *at++ = WHITE;
    add(b, FILL_COLOR, data, 3);
    in = (const unsigned char *)hint->distance;
    for (i = 0; *in && i < 8 && b->count < PN_MAX_ARGS - 12; i++)
        x += glyph(b, p->twin, (unsigned)next_character(&in), x, y, h);
    if (hint->unit && hint->unit[0])
        x += glyph_w(h) / 3;
    in = (const unsigned char *)(hint->unit ? hint->unit : "");
    for (i = 0; *in && i < 4 && b->count < PN_MAX_ARGS - 6; i++)
        x += glyph(b, p->twin, (unsigned)next_character(&in), x, y, h);
    add_visibility(b, p->twin, 1);
}

/* ---- the roundabout ---------------------------------------------------------------------------------------------
 * Drawn in the 6WB plane like the arrows (nbte.nav), then taken to the profile with its scale and offset, and moved
 * by the owner's HUD layout like an arrow. White is the way driven: in at the bottom, round anticlockwise (traffic on
 * the right) to the exit, which leaves as an arm with a head; the rest of the ring is grey. */
#define RING_X 110
#define RING_Y 88
#define RING_OUT 37
#define RING_IN 24
#define RING_STEP 24                /* degrees between the points of an arc */
#define RING_GAP 32                 /* degrees from the middle of an arm to the grey rest of the ring */
#define RING_LEAST 30               /* a shorter grey rest would be a dot: left out */
#define ARM_HALF 9
#define HEAD_HALF 22
#define HEAD_FROM 3                /* beyond the ring: where the arm ends and the head starts */
#define HEAD_TIP 37

struct ring_frame {
    const struct pn_profile *profile;
    long f1000, dx1000, dy1000;    /* 6WB plane -> profile: x * f + dx (thousandths) */
    int moved, cx, cy;             /* the owner's HUD layout, around the ring's middle in the profile */
};

static void ring_map(const struct ring_frame *r, long x, long y, int *ox, int *oy)
{
    long px = (x * r->f1000 + r->dx1000 + (x * r->f1000 + r->dx1000 >= 0 ? 500 : -500)) / 1000;
    long py = (y * r->f1000 + r->dy1000 + (y * r->f1000 + r->dy1000 >= 0 ? 500 : -500)) / 1000;
    if (r->moved) {
        px = r->cx + (px - r->cx) * pn_layout.arrow_size / 100 + pn_layout.arrow_x;
        py = r->cy + (py - r->cy) * pn_layout.arrow_size / 100 + pn_layout.arrow_y;
    }
    *ox = (int)px;
    *oy = (int)py;
}

/* Ring points are in thousandths of a 6WB pixel: no floating point, the QNX build has no soft-float helpers. */
static long round_milli(long v) { return (v + (v >= 0 ? 500 : -500)) / 1000; }

static void ring_polygon(struct builder *b, const struct ring_frame *r, int id, const long (*points)[2], int count)
{
    unsigned char data[6 + 4 * PN_ARROW_POINTS], *at = data;
    int i, x, y;
    put16(&at, b->profile->plane); put16(&at, (unsigned)id); *at++ = FILLED; *at++ = (unsigned char)count;
    for (i = 0; i < count; i++) {
        ring_map(r, round_milli(points[i][0]), round_milli(points[i][1]), &x, &y);
        put_point(&at, b->profile, x, y);
    }
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
}

/* sin of whole degrees, times 10000 (no libm on QNX). */
static long sine(int degrees)
{
    static const short quarter[91] = {
    0, 175, 349, 523, 698, 872, 1045, 1219, 1392, 1564, 1736, 1908, 2079,
    2250, 2419, 2588, 2756, 2924, 3090, 3256, 3420, 3584, 3746, 3907, 4067, 4226,
    4384, 4540, 4695, 4848, 5000, 5150, 5299, 5446, 5592, 5736, 5878, 6018, 6157,
    6293, 6428, 6561, 6691, 6820, 6947, 7071, 7193, 7314, 7431, 7547, 7660, 7771,
    7880, 7986, 8090, 8192, 8290, 8387, 8480, 8572, 8660, 8746, 8829, 8910, 8988,
    9063, 9135, 9205, 9272, 9336, 9397, 9455, 9511, 9563, 9613, 9659, 9703, 9744,
    9781, 9816, 9848, 9877, 9903, 9925, 9945, 9962, 9976, 9986, 9994, 9998, 10000
    };
    degrees %= 360;
    if (degrees < 0)
        degrees += 360;
    if (degrees <= 90)
        return quarter[degrees];
    if (degrees <= 180)
        return quarter[180 - degrees];
    if (degrees <= 270)
        return -quarter[degrees - 180];
    return -quarter[360 - degrees];
}

/* A point at `radius` from the ring's middle, `degrees` clockwise from up, `side` px across (to the right). */
static void ring_at(int degrees, int radius, int side, long *point)
{
    long s = sine(degrees), c = sine(degrees + 90);
    point[0] = RING_X * 1000L + (radius * s + side * c) / 10;
    point[1] = RING_Y * 1000L + (-radius * c + side * s) / 10;
}

static void fill(struct builder *b, int colour)
{
    unsigned char data[3], *at = data;
    put16(&at, b->profile->plane); *at++ = (unsigned char)colour;
    add(b, FILL_COLOR, data, 3);
}

/* The 6WB plane -> profile mapping; (x, y): the point of the 6WB plane the owner's layout scales around. */
static void ring_frame_init(struct ring_frame *r, const struct pn_profile *p, int x, int y, int moved)
{
    r->profile = p;
    r->f1000 = p->f1000;
    r->dx1000 = p->dx1000;
    r->dy1000 = p->dy1000;
    r->moved = 0;
    ring_map(r, x, y, &r->cx, &r->cy);
    r->moved = moved;
}

/* A part of the ring, clockwise from one angle to the other, as one outline. */
static void ring_arc(struct builder *b, const struct ring_frame *r, int id, int from, int to)
{
    long q[2 * (360 / RING_STEP + 1)][2];
    int steps = (to - from + RING_STEP - 1) / RING_STEP, k;
    if (steps < 1)
        return;
    for (k = 0; k <= steps; k++) {
        int at = from + (to - from) * k / steps;
        ring_at(at, RING_OUT, 0, q[k]);
        ring_at(at, RING_IN, 0, q[2 * steps + 1 - k]);
    }
    ring_polygon(b, r, id, (const long (*)[2])q, 2 * steps + 2);
}

/* The exit number in the middle of the ring: one digit or two smaller ones. */
static void ring_number(struct builder *b, const struct ring_frame *r, int id, const char *number)
{
    long q[PN_ARROW_POINTS][2];
    int digits = (int)strlen(number), high = digits > 1 ? 23 : 30, i, k, n;
    for (n = 0; n < digits; n++) {
        const struct pn_drawing *digit = &pn_digits[number[n] - '0'];
        long left = RING_X * 1000L + (n * 72 - (digits * 72 - 8) / 2) * 10L * high;    /* 64 wide, 8 apart */
        for (i = 0; i < digit->count; i++) {
            const struct pn_shape *shape = &pn_shapes[digit->first + i];
            for (k = 0; k < shape->count; k++) {
                q[k][0] = left + pn_points[shape->at + k][0] * 10L * high;
                q[k][1] = RING_Y * 1000L + (pn_points[shape->at + k][1] - 50) * 10L * high;
            }
            ring_polygon(b, r, id++, (const long (*)[2])q, shape->count);
        }
    }
}

static void add_roundabout(struct builder *b, const struct pn_hint *hint, int moved)
{
    const struct pn_profile *p = b->profile;
    struct ring_frame r;
    long q[7][2];
    int exit = hint->exit_angle;
    int id = 0;
    char number[4];
    ring_frame_init(&r, p, RING_X, RING_Y, moved);
    while (exit > 180)
        exit -= 360;
    while (exit <= -180)
        exit += 360;
    if (exit > 135)                 /* a U-turn leaves beside the entry, on the left (anticlockwise) */
        exit = -135;
    if (exit < -135)
        exit = -135;
    if (p->grey && exit - RING_GAP - (-180 + RING_GAP) > RING_LEAST) {
        fill(b, p->grey);
        ring_arc(b, &r, id++, -180 + RING_GAP, exit - RING_GAP);
    }
    fill(b, WHITE);
    ring_arc(b, &r, id++, exit, 180);
    /* the entry from below, the exit arm and its head */
    ring_at(180, RING_IN + 2, -ARM_HALF, q[0]);
    ring_at(180, RING_IN + 2, ARM_HALF, q[1]);
    ring_at(180, RING_OUT + 19, ARM_HALF, q[2]);
    ring_at(180, RING_OUT + 19, -ARM_HALF, q[3]);
    ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
    ring_at(exit, RING_IN + 2, -ARM_HALF, q[0]);
    ring_at(exit, RING_OUT + HEAD_FROM, -ARM_HALF, q[1]);
    ring_at(exit, RING_OUT + HEAD_FROM, -HEAD_HALF, q[2]);
    ring_at(exit, RING_OUT + HEAD_TIP, 0, q[3]);
    ring_at(exit, RING_OUT + HEAD_FROM, HEAD_HALF, q[4]);
    ring_at(exit, RING_OUT + HEAD_FROM, ARM_HALF, q[5]);
    ring_at(exit, RING_IN + 2, ARM_HALF, q[6]);
    ring_polygon(b, &r, id++, (const long (*)[2])q, 7);
    snprintf(number, sizeof number, "%d", hint->exit > 99 ? 99 : hint->exit);
    ring_number(b, &r, id, number);
}

/* ---- the speed camera ------------------------------------------------------------------------------------------
 * Waze's speed camera alert, drawn where the arrow stands and mapped like the ring: a camera seen from the front
 * (a white body with cut corners, a grey lens with a white middle, a grey flash), on a white post. */
static void camera_octagon(long (*q)[2], int cx, int cy, int w, int h, int cut)
{
    const int points[8][2] = {     /* clockwise from the top of the left side */
        { cx - w, cy - h + cut }, { cx - w + cut, cy - h }, { cx + w - cut, cy - h }, { cx + w, cy - h + cut },
        { cx + w, cy + h - cut }, { cx + w - cut, cy + h }, { cx - w + cut, cy + h }, { cx - w, cy + h - cut } };
    int k;
    for (k = 0; k < 8; k++) {
        q[k][0] = points[k][0] * 1000L;
        q[k][1] = points[k][1] * 1000L;
    }
}

static void add_camera(struct builder *b, int moved)
{
    struct ring_frame r;
    long q[8][2];
    int id = 0, cx = RING_X, cy = RING_Y - 10;
    ring_frame_init(&r, b->profile, RING_X, RING_Y, moved);
    fill(b, WHITE);
    q[0][0] = (cx - 5) * 1000L; q[0][1] = (cy + 20) * 1000L;          /* the post */
    q[1][0] = (cx + 5) * 1000L; q[1][1] = (cy + 20) * 1000L;
    q[2][0] = (cx + 5) * 1000L; q[2][1] = (cy + 50) * 1000L;
    q[3][0] = (cx - 5) * 1000L; q[3][1] = (cy + 50) * 1000L;
    ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
    camera_octagon(q, cx, cy, 38, 26, 9);                              /* the body */
    ring_polygon(b, &r, id++, (const long (*)[2])q, 8);
    fill(b, GREY);
    camera_octagon(q, cx - 6, cy, 17, 17, 7);                          /* the lens */
    ring_polygon(b, &r, id++, (const long (*)[2])q, 8);
    q[0][0] = (cx + 20) * 1000L; q[0][1] = (cy - 18) * 1000L;          /* the flash */
    q[1][0] = (cx + 31) * 1000L; q[1][1] = (cy - 18) * 1000L;
    q[2][0] = (cx + 31) * 1000L; q[2][1] = (cy - 10) * 1000L;
    q[3][0] = (cx + 20) * 1000L; q[3][1] = (cy - 10) * 1000L;
    ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
    fill(b, WHITE);
    camera_octagon(q, cx - 6, cy, 7, 7, 3);                            /* the lens' middle */
    ring_polygon(b, &r, id++, (const long (*)[2])q, 8);
}

/* A turn: its filled outlines, the road not taken first. `moved`: around the middle of the arrow's own box. */
static void add_arrow(struct builder *b, int arrow, int moved)
{
    const struct pn_shape *shapes = &pn_shapes[pn_arrows[arrow].first];
    const short (*all)[2] = &pn_points[shapes[0].at];
    unsigned char data[6 + 4 * PN_ARROW_POINTS], *at;
    struct ring_frame r;
    int count = pn_arrows[arrow].count, total = 0, colour = -1, i, k, x, y;
    int x0 = all[0][0], x1 = x0, y0 = all[0][1], y1 = y0;
    for (i = 0; i < count; i++)
        total += shapes[i].count;
    for (i = 1; i < total; i++) {
        x0 = all[i][0] < x0 ? all[i][0] : x0;
        x1 = all[i][0] > x1 ? all[i][0] : x1;
        y0 = all[i][1] < y0 ? all[i][1] : y0;
        y1 = all[i][1] > y1 ? all[i][1] : y1;
    }
    ring_frame_init(&r, b->profile, (x0 + x1) / 2, (y0 + y1) / 2, moved);
    for (i = 0; i < count; i++) {
        int wanted = shapes[i].context ? b->profile->grey : WHITE;
        if (!wanted)
            continue;
        if (wanted != colour)
            fill(b, colour = wanted);
        at = data; put16(&at, b->profile->plane); put16(&at, (unsigned)i); *at++ = FILLED; *at++ = shapes[i].count;
        for (k = 0; k < shapes[i].count; k++) {
            ring_map(&r, pn_points[shapes[i].at + k][0], pn_points[shapes[i].at + k][1], &x, &y);
            put_point(&at, b->profile, x, y);
        }
        add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
    }
}

int pn_hud_top;
int pn_street;

/* The HUD tachometer keeps the top rows: only on the 6WB HUD picture, and only while the twin is not ours. */
static int sharing(const struct pn_profile *p)
{
    return pn_hud_top > 0 && !pn_layout.digits && !strcmp(p->name, "6wb-hud");
}

static void add_show_in(struct builder *b, const struct pn_hint *hint, int text_only);

/* With rows kept, the owner's layout is shrunk into the rows left and moved down by half the rows kept: the arrow,
 * the roundabout and the camera all follow the layout. */
static void add_show(struct builder *b, const struct pn_hint *hint, int text_only)
{
    struct pn_layout saved = pn_layout;
    if (sharing(b->profile)) {
        int top = pn_hud_top > 40 ? 40 : pn_hud_top;
        pn_layout.arrow_size = pn_layout.arrow_size * (72 - top) / 72;
        pn_layout.arrow_y += (top + 1) / 2;
    }
    add_show_in(b, hint, text_only);
    pn_layout = saved;
}

static void add_show_in(struct builder *b, const struct pn_hint *hint, int text_only)
{
    const struct pn_profile *p = b->profile;
    unsigned char data[4], *at;
    int digits = pn_layout.digits && on_hud(p), moved = on_hud(p) && (pn_layout.arrow_x || pn_layout.arrow_y ||
                                                                        pn_layout.arrow_size != 100);
    if (text_only) {
        if (digits) {
            add_digits(b, hint);
            return;
        }
        add_text(b, p->distance, hint->distance, TEXT_LIMIT);
        add_text(b, p->unit, hint->unit, UNIT_LIMIT);
        return;
    }
    at = data; put16(&at, p->plane);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    at = data; put16(&at, p->plane); *at++ = 0;
    add(b, LINE_WIDTH, data, 3);
    if (hint->camera)
        add_camera(b, moved);
    else if (hint->exit > 0)
        add_roundabout(b, hint, moved);
    else
        add_arrow(b, hint->arrow, moved);
    if (!sharing(p)) {               /* the twin is the tachometer's strip while it keeps the top rows */
        at = data; put16(&at, p->twin); put16(&at, p->plane);
        add(b, SWITCH_VISIBILITY, data, 4);
    }
    add_visibility(b, p->plane, 1);
    if (sharing(p))                  /* the plane shown hides the twin on the 6WB: the strip back on */
        add_visibility(b, p->twin, 1);
    if (digits) {                    /* our digits in the twin picture; the display's texts empty and hidden */
        add_text(b, p->distance, "", TEXT_LIMIT);
        add_text(b, p->unit, "", UNIT_LIMIT);
        add_visibility(b, p->distance, 0);
        add_visibility(b, p->unit, 0);
        add_digits(b, hint);
        add_visibility(b, p->area, 1);
        return;
    }
    if (!sharing(p))
        add_visibility(b, p->twin, 0);
    add_visibility(b, p->distance, 1);
    add_visibility(b, p->unit, 1);
    add_text(b, p->distance, hint->distance, TEXT_LIMIT);
    add_text(b, p->unit, hint->unit, UNIT_LIMIT);
    add_visibility(b, p->area, 1);
}

static const struct pn_target *find_target(const char *name)
{
    int i;
    for (i = 0; i < PN_TARGET_COUNT; i++)
        if (!strcmp(pn_targets[i].name, name))
            return &pn_targets[i];
    return 0;
}

int pn_target_street(const char *name)
{
    const struct pn_target *target = find_target(name);
    int i;
    if (!target)
        return -1;
    for (i = 0; target->profiles[i] >= 0; i++) {
        unsigned handle = pn_profiles[target->profiles[i]].street;
        if (handle)
            return (int)handle;
    }
    return 0;
}

static void add_street(struct builder *b, const char *road)
{
    unsigned handle = b->profile->street;
    if (pn_street && handle) {
        add_text(b, handle, road, TEXT_LIMIT);
        add_visibility(b, handle, road[0] != 0);
    }
}

int pn_show_args(const char *target_name, const struct pn_hint *hint, int text_only, char out[][PN_ARG_BYTES])
{
    const struct pn_target *target = find_target(target_name);
    struct builder b = { 0, out, 0 };
    int i;
    if (!target || hint->arrow < 0 || hint->arrow >= PN_ARROW_COUNT)
        return -1;
    for (i = 0; target->profiles[i] >= 0; i++) {
        b.profile = &pn_profiles[target->profiles[i]];
        add_show(&b, hint, text_only);
        add_street(&b, hint->road);
    }
    return b.count;
}

int pn_hide_args(const char *target_name, char out[][PN_ARG_BYTES])
{
    const struct pn_target *target = find_target(target_name);
    struct builder b = { 0, out, 0 };
    int i;
    if (!target)
        return -1;
    for (i = 0; target->profiles[i] >= 0; i++) {
        b.profile = &pn_profiles[target->profiles[i]];
        add_visibility(&b, b.profile->area, 0);
        add_street(&b, "");
    }
    return b.count;
}

int pn_song_args(const char *target_name, const char *text, int with_hint, char out[][PN_ARG_BYTES])
{
    const struct pn_target *target = find_target(target_name);
    struct builder b = { 0, out, 0 };
    int i;
    if (!target)
        return -1;
    for (i = 0; target->profiles[i] >= 0; i++) {
        const struct pn_profile *p = b.profile = &pn_profiles[target->profiles[i]];
        if (!p->street || !on_hud(p))
            continue;
        if (text && !with_hint) {
            unsigned char data[2], *at = data;
            put16(&at, p->plane);
            add(&b, REMOVE_ALL_ITEMS, data, 2);
            at = data;
            put16(&at, p->twin);
            if (sharing(p))              /* the twin is the tachometer's strip */
                add_visibility(&b, p->twin, 1);
            else
                add(&b, REMOVE_ALL_ITEMS, data, 2);
            add_text(&b, p->distance, "", TEXT_LIMIT);
            add_text(&b, p->unit, "", UNIT_LIMIT);
            add_visibility(&b, p->distance, 0);
            add_visibility(&b, p->unit, 0);
        }
        if (!text && !with_hint)
            add_visibility(&b, p->area, 0);
        add_text(&b, p->street, text ? text : "", TEXT_LIMIT);
        add_visibility(&b, p->street, text != 0);
        if (text && !with_hint)
            add_visibility(&b, p->area, 1);
    }
    return b.count;
}

/* The lane cells (6WB, cluster and HUD alike): 0x23 and 0x24 sit in the same place under the turn picture.
 * Facts measured on a car (F33, 6WB + HUD), not by us: the cluster's lane row is 283 x 40 in its own coordinates;
 * the HUD's is 184 x 17 but drawn at y 73-89 (the coordinates go on below the 120 x 72 picture); both are centred
 * under the picture. The 6WB fills polygons only (LineWidth / outline style draw nothing), and a slanted edge
 * touching row 0 of the cluster's row loses its top rows, so nothing starts at y 0 there. */
#define LANE_CELL_A 0x24
#define LANE_CELL_B 0x23

/* The row is a piece of road seen from behind the wheel: solid edges, dashes between the lanes, the lane to take
 * filled. Sizes in pixels of the display. */
struct lane_geometry {
    int width, top, bottom;        /* the cell's drawable width; first and last row of the road */
    int across, along;             /* arrow drawing -> display, thousandths: over the road and into the distance */
    int least, margin, line;       /* narrowest lane when there is room; free beside an arrow; line width less one */
};

#define LANE_STEM    32            /* x of the stem all lane drawings share */
#define LANE_BOTTOM  35            /* y of its foot */
#define LANE_FAR     800           /* thousandths of its width the road has at the far end */
#define LANE_ROAD    GREY          /* dark grey, dark red at night */
#define LANE_TAKE    5             /* orange, orange or red at night */
#define LANE_LINES   WHITE         /* also the way to go; index 6, white in one car, is orange on orange elsewhere */
#define LANE_OTHER   2             /* light grey, orange at night: the arrows of the other lanes */
#define LANE_UTURN    4            /* directions: 0 straight, 1 slight, 2 turn, 3 sharp, 4 U-turn; < 0 to the left */

static const struct lane_geometry cluster_lanes = { 283, 3, 39, 1000, 830, 50, 10, 2 };
static const struct lane_geometry hud_lanes = { 184, 73, 89, 480, 380, 26, 5, 1 };

/* One lane: bit (direction + LANE_UTURN) for every direction it allows, and for those to drive now. */
struct lane_picture {
    unsigned all, wanted;
    int left, right;               /* its extent, in units of the drawings from the stem */
};

/* The same limits as pn_arrow_of. 180 degrees has no side: a U-turn to the left, as in right-hand traffic. */
static int lane_direction(int angle)
{
    int off = angle < 0 ? -angle : angle;
    int kind = off < 20 ? 0 : off < 65 ? 1 : off < 115 ? 2 : off < 165 ? 3 : LANE_UTURN;
    return angle < 0 || off >= 180 ? -kind : kind;
}

/* The drawing of a direction. Next to others it leaves the stem lower; a plain turn only when something goes up
 * above it (straight or slight), so left + right is a T and a turn over a U-turn stays on top. */
static const struct pn_shape *lane_shape(int direction, unsigned all)
{
    int kind = direction < 0 ? -direction : direction;
    int others = (all & (all - 1)) != 0, upward = (all & (7u << (LANE_UTURN - 1))) != 0;
    int drawing = PN_LANE_STRAIGHT + kind;
    if (kind && (kind == 2 ? upward : others))
        drawing += PN_LANE_SLIGHT_RIGHT_BESIDE - PN_LANE_SLIGHT_RIGHT;
    return &pn_shapes[pn_lane_arrows[drawing].first];
}

static void lane_picture(struct lane_picture *out, const struct pn_lane *lane)
{
    int i, direction;
    out->all = out->wanted = 0;
    for (i = 0; i < lane->angle_count; i++)
        out->all |= 1u << (lane_direction(lane->angles[i]) + LANE_UTURN);
    if (lane->has_highlight)
        out->wanted = 1u << (lane_direction(lane->highlight) + LANE_UTURN);
    out->all |= out->wanted;
    if (!out->all)
        out->all = 1u << LANE_UTURN;                      /* no angle at all: straight on */
    if (lane->status == PN_LANE_NOT_GOOD)
        out->wanted = 0;
    else if (!out->wanted)
        out->wanted = out->all;
    out->left = out->right = 0;
    for (direction = -LANE_UTURN; direction <= LANE_UTURN; direction++) {
        const struct pn_shape *shape = lane_shape(direction, out->all);
        if (!(out->all & 1u << (direction + LANE_UTURN)))
            continue;
        for (i = 0; i < shape->count; i++) {
            int x = (pn_points[shape->at + i][0] - LANE_STEM) * (direction < 0 ? -1 : 1);
            out->left = x < out->left ? x : out->left;
            out->right = x > out->right ? x : out->right;
        }
    }
}

/* Thousandths to whole pixels, to the nearest. */
static int lane_pixels(int thousandths)
{
    return thousandths < 0 ? -((-thousandths + 500) / 1000) : (thousandths + 500) / 1000;
}

/* x on the display of a point of the road: `lateral` thousandths of a pixel right of its middle at the near end. */
static int road_x(const struct lane_geometry *g, int lateral, int y)
{
    int narrow = (1000 - LANE_FAR) * (g->bottom - y) / (g->bottom - g->top);
    return g->width / 2 + lane_pixels(lateral / 1000 * (1000 - narrow) + lateral % 1000 * (1000 - narrow) / 1000);
}

/* The road between two laterals and two rows. line: a stripe this wide from `left` on, the same at both ends. */
static void road_piece(struct builder *b, unsigned cell, const struct lane_geometry *g, int left, int right,
                       int far, int near, int line, int *item)
{
    unsigned char data[6 + 4 * 4], *at = data;
    int x[4], y[4], i;
    x[0] = road_x(g, left, near); x[1] = road_x(g, left, far);
    x[2] = line ? x[1] + line : road_x(g, right, far);
    x[3] = line ? x[0] + line : road_x(g, right, near);
    y[0] = y[3] = near; y[1] = y[2] = far;
    put16(&at, cell); put16(&at, (unsigned)(*item)++); *at++ = FILLED; *at++ = 4;
    for (i = 0; i < 4; i++) { put16(&at, (unsigned)x[i] & 0xFFFF); put16(&at, (unsigned)y[i]); }
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
}

static void lane_color(struct builder *b, unsigned cell, int color)
{
    unsigned char data[3], *at = data;
    put16(&at, cell); *at = (unsigned char)color;
    add(b, FILL_COLOR, data, 3);
}

/* The directions `which` of one lane, its middle at `lateral`; across, along: the scale of this row. */
static void lane_polygons(struct builder *b, unsigned cell, const struct lane_geometry *g,
                          const struct lane_picture *lane, unsigned which, int lateral, int across, int along,
                          int *item)
{
    int direction, i, foot = g->bottom - (g->bottom - g->top - lane_pixels(LANE_BOTTOM * along)) / 2;
    for (direction = -LANE_UTURN; direction <= LANE_UTURN; direction++) {
        unsigned char data[6 + 4 * PN_ARROW_POINTS], *at = data;
        const struct pn_shape *shape = lane_shape(direction, lane->all);
        if (!(which & 1u << (direction + LANE_UTURN)))
            continue;
        put16(&at, cell); put16(&at, (unsigned)(*item)++); *at++ = FILLED; *at++ = shape->count;
        for (i = 0; i < shape->count; i++) {
            int x = (pn_points[shape->at + i][0] - LANE_STEM) * (direction < 0 ? -1 : 1);
            int y = foot - lane_pixels((LANE_BOTTOM - pn_points[shape->at + i][1]) * along);
            put16(&at, (unsigned)road_x(g, lateral + (2 * x - lane->left - lane->right) * across / 2, y) & 0xFFFF);
            put16(&at, (unsigned)y);
        }
        add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
    }
}

/* The road without arrows: surface, the lanes to take (bits of `take`), edges and dashes. */
static void lane_road(struct builder *b, unsigned cell, const struct lane_geometry *g, int count, int pitch,
                      unsigned take, int *item)
{
    int edge = count * pitch * 500, k, dash = (g->bottom - g->top) * 2 / 5;
    lane_color(b, cell, LANE_ROAD);
    road_piece(b, cell, g, -edge, edge, g->top, g->bottom, 0, item);
    lane_color(b, cell, LANE_TAKE);
    for (k = 0; k < count; k++)
        if (take & 1u << k)
            road_piece(b, cell, g, k * pitch * 1000 - edge, (k + 1) * pitch * 1000 - edge, g->top, g->bottom, 0, item);
    lane_color(b, cell, LANE_LINES);
    for (k = 0; k <= count; k++) {
        int at = k * pitch * 1000 - edge - (k == count ? g->line * 1000 : 0);
        if (k == 0 || k == count) {
            road_piece(b, cell, g, at, at, g->top, g->bottom, g->line, item);
            continue;
        }
        road_piece(b, cell, g, at, at, g->top, g->top + dash, g->line, item);
        road_piece(b, cell, g, at, at, g->bottom - dash, g->bottom, g->line, item);
    }
}

/* Empties `cell` and draws the row into it. The lanes to take are the preferred ones, or the good ones when the phone
 * prefers none; a good lane beside preferred ones only gets the white arrow. The phone does not say in which lane the
 * car is, so nothing here marks that. Lanes too many for the cell get narrower, with smaller arrows. */
static void lane_row(struct builder *b, unsigned cell, const struct lane_geometry *g, const struct pn_lane_set *lanes)
{
    struct lane_picture pictures[PN_LANES];
    int count = lanes->count < PN_LANES ? lanes->count : PN_LANES, widest = 1, item = 0, k, pass, pitch;
    int across = g->across, along = g->along;
    unsigned good = 0, take = 0;
    unsigned char data[2], *at = data;
    put16(&at, cell);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    if (count < 1)
        return;
    for (k = 0; k < count; k++) {
        lane_picture(&pictures[k], &lanes->lanes[k]);
        if (pictures[k].right - pictures[k].left > widest)
            widest = pictures[k].right - pictures[k].left;
        good |= lanes->lanes[k].status != PN_LANE_NOT_GOOD ? 1u << k : 0;
        take |= lanes->lanes[k].status == PN_LANE_PREFERRED ? 1u << k : 0;
    }
    take = take ? take : good;
    pitch = lane_pixels(widest * across) + g->margin;
    pitch = pitch < g->least ? g->least : pitch;
    if (pitch * count > g->width - 3)
        pitch = (g->width - 3) / count;
    if (widest * across > (pitch - g->margin) * 1000) {
        across = (pitch - g->margin) * 1000 / widest;
        along = (along + along * across / g->across) / 2;
    }
    lane_road(b, cell, g, count, pitch, take, &item);
    for (pass = 0; pass < 3; pass++) {     /* other lanes and directions; those of a filled lane; the way to go */
        lane_color(b, cell, pass == 0 ? LANE_OTHER : pass == 1 ? LANE_ROAD : LANE_LINES);
        for (k = 0; k < count; k++) {
            unsigned other = pictures[k].all & ~pictures[k].wanted, filled = take >> k & 1;
            unsigned which = pass == 2 ? pictures[k].wanted : (unsigned)pass == filled ? other : 0;
            lane_polygons(b, cell, g, &pictures[k], which, (2 * k + 1 - count) * pitch * 500, across, along, &item);
        }
    }
}

static const struct pn_profile *target_profile(const struct pn_target *target, const char *name)
{
    int i;
    for (i = 0; target->profiles[i] >= 0; i++)
        if (!strcmp(pn_profiles[target->profiles[i]].name, name))
            return &pn_profiles[target->profiles[i]];
    return 0;
}

int pn_lane_args(const char *target_name, const struct pn_lane_set *lanes, struct pn_lane_cells *cells,
                 char out[][PN_ARG_BYTES])
{
    const struct pn_target *target = find_target(target_name);
    struct builder b = { 0, out, 0 };
    if (!target)
        return -1;
    if ((b.profile = target_profile(target, "6wb")) != 0) {
        if (!lanes || !lanes->count) {
            add_visibility(&b, LANE_CELL_A, 0);
            add_visibility(&b, LANE_CELL_B, 0);
            cells->cluster = 0;
        } else {
            /* Draw the hidden cell, show it, and only then hide the one that was shown: hidden first, the
             * cluster dims the lower cell while the upper one is shown (seen on a car); a SwitchVisibility
             * alone dims it too. */
            unsigned draw = cells->cluster == LANE_CELL_A ? LANE_CELL_B : LANE_CELL_A;
            lane_row(&b, draw, &cluster_lanes, lanes);
            add_visibility(&b, draw, 1);
            add_visibility(&b, draw == LANE_CELL_A ? LANE_CELL_B : LANE_CELL_A, 0);
            cells->cluster = draw;
        }
    }
    if ((b.profile = target_profile(target, "6wb-hud")) != 0) {
        /* One cell, redrawn in place: showing or hiding a HUD lane cell during the stock navigation's speed
         * camera warning takes the warning away (seen on a car), redrawing the shown cell does not. So the
         * visibility changes only when the row comes and goes. The HUD does not dim. */
        if (!lanes || !lanes->count) {
            if (cells->hud)
                add_visibility(&b, LANE_CELL_A, 0);
            cells->hud = 0;
        } else {
            lane_row(&b, LANE_CELL_A, &hud_lanes, lanes);
            if (!cells->hud)
                add_visibility(&b, LANE_CELL_A, 1);
            cells->hud = 1;
        }
    }
    return b.count;
}

void pn_lane_text(const struct pn_lane_set *lanes, char *out, size_t capacity)
{
    size_t n = 0;
    int k;
    for (k = 0; lanes && k < lanes->count && n + 1 < capacity; k++)
        out[n++] = lanes->lanes[k].status == PN_LANE_PREFERRED ? '*'
                 : lanes->lanes[k].status == PN_LANE_GOOD ? 'o' : '.';
    out[n] = 0;
}

const char *pn_arrow_text(int arrow)
{
    static const char *const texts[PN_ARROW_COUNT] = {
        "straight", "slight right", "right", "slight left", "left", "U-turn", "sharp right", "sharp left",
        "keep right", "keep left", "exit right", "exit left", "right at the end", "left at the end", "merge",
        "U-turn right", "arrival", "arrival, right", "arrival, left" };
    return arrow >= 0 && arrow < PN_ARROW_COUNT ? texts[arrow] : "?";
}

/* UTF-8 for the HMI pad (the plugin sends it as a UTF-16 string: Cyrillic shows), at most `characters` characters;
 * control characters and broken sequences are left out, a character that does not fit is not cut. */
static size_t pad_text(char *out, size_t capacity, const char *text, int characters)
{
    const unsigned char *in = (const unsigned char *)text;
    size_t n = 0;
    while (*in && characters > 0) {
        unsigned long c = next_character(&in);
        size_t size = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (c < 0x20 || c == 0x7F || c == 0xFFFD)
            continue;
        if (n + size >= capacity)
            break;
        if (size == 1) {
            out[n++] = (char)c;
        } else {
            int shift = 6 * (int)(size - 1);
            out[n++] = (char)((size == 2 ? 0xC0 : size == 3 ? 0xE0 : 0xF0) | (c >> shift));
            while ((shift -= 6) >= 0)
                out[n++] = (char)(0x80 | ((c >> shift) & 0x3F));
        }
        characters--;
    }
    out[n] = 0;
    return n;
}

void pn_tile(const struct pn_hint *hint, char *out, size_t capacity)
{
    static const char *const names[] = { PN_ARROW_NAMES };
    char whole[256], line[4 * PN_TILE_ROOM + 1];
    const char *picture;
    if (!hint) {
        snprintf(out, capacity, "none\nNo route\n");
        return;
    }
    picture = hint->camera ? "camera" : hint->exit ? "roundabout"
              : names[hint->arrow >= 0 && hint->arrow < PN_ARROW_COUNT ? hint->arrow : 0];
    snprintf(whole, sizeof whole, "%s%s%s%s%s", hint->distance, hint->unit ? " " : "", hint->unit ? hint->unit : "",
             hint->road[0] ? "  " : "", hint->road);
    pad_text(line, sizeof line, whole, PN_TILE_ROOM);
    snprintf(out, capacity, "%s\n%s\n", picture, line);
}
void pn_tile_info(const struct pn_hint *hint, char *out, size_t capacity)
{
    int n;
    out[0] = 0;
    if (!hint)
        return;
    n = snprintf(out, capacity, "%s%s%s", hint->distance, hint->unit ? " " : "", hint->unit ? hint->unit : "");
    if (hint->road[0] && n >= 0 && (size_t)n < capacity)
        snprintf(out + n, capacity - (size_t)n, "%s%s", n ? "  " : "", hint->road);
}

/* Copies at most `characters` UTF-8 characters, never half of one. */
static void cut_text(char *out, size_t capacity, const char *text, int characters)
{
    size_t n = 0;
    while (text[n] && n + 1 < capacity) {
        if (((unsigned char)text[n] & 0xC0) != 0x80 && characters-- == 0)
            break;
        n++;
    }
    while (n && text[n] && ((unsigned char)text[n] & 0xC0) == 0x80)       /* stopped by the capacity inside one */
        n--;
    memcpy(out, text, n);
    out[n] = 0;
}

static int characters_of(const char *text)
{
    int n = 0;
    for (; *text; text++)
        n += ((unsigned char)*text & 0xC0) != 0x80;
    return n;
}

void pn_song_text(const struct pn_track *track, long elapsed, long total, char *out, size_t capacity)
{
    const char *title = track->title, *artist = track->artist;
    if (artist[0] && characters_of(title) + 3 + characters_of(artist) <= PN_SONG_ROOM) {
        snprintf(out, capacity, "%s - %s", title, artist);
        return;
    }
    cut_text(out, capacity, artist[0] && elapsed * 2 >= total ? artist : title, PN_SONG_ROOM);
}

void pn_screen(const struct pn_view *view, char *out, size_t capacity)
{
    char phone[64], now[64], road[160], media[200], place[32], title[PN_TITLE_BYTES], lanes[PN_LANES + 1];
    if (view->age_s < 0 && !view->hook)
        snprintf(phone, sizeof phone, "Phone: no data, hook off");
    else if (view->age_s < 0 && view->reconnect)
        snprintf(phone, sizeof phone, "Phone: reconnect to start hints");
    else if (view->age_s < 0)
        snprintf(phone, sizeof phone, "Phone: no data yet");
    else if (!view->guidance_messages)
        snprintf(phone, sizeof phone, "Phone: connected, no route");
    else if (view->age_s < 5 && view->note && view->note[0])
        snprintf(phone, sizeof phone, "Phone: %.20s", view->note);
    else if (view->age_s < 5)
        snprintf(phone, sizeof phone, "Phone: route guidance");
    else
        snprintf(phone, sizeof phone, "Phone: no data for %ld s", view->age_s);
    if (view->hint && view->hint->camera)
        snprintf(now, sizeof now, "Next: speed camera, %s %s", view->hint->distance, view->hint->unit);
    else if (view->hint && view->hint->exit > 0)
        snprintf(now, sizeof now, "Next: roundabout exit %d, %s %s", view->hint->exit, view->hint->distance,
                 view->hint->unit);
    else if (view->hint)
        snprintf(now, sizeof now, "Next: %s, %s %s", pn_arrow_text(view->hint->arrow), view->hint->distance,
                 view->hint->unit);
    else
        snprintf(now, sizeof now, "Next: -");
    pn_lane_text(view->lanes, lanes, sizeof lanes);
    if (view->hint && view->hint->road[0] && lanes[0])
        snprintf(road, sizeof road, "%s Onto: %.*s", lanes, 26 - (int)strlen(lanes) - 1, view->hint->road);
    else if (view->hint && view->hint->road[0])
        snprintf(road, sizeof road, "Onto: %.26s", view->hint->road);
    else if (lanes[0])
        snprintf(road, sizeof road, "Lanes: %s", lanes);
    else
        snprintf(road, sizeof road, " ");
    if (!view->media) {
        snprintf(media, sizeof media, "Media list: off");
    } else if (view->media_error) {
        snprintf(media, sizeof media, "Media list: not sent (%d)", view->media_error);
    } else if (!view->track && view->playing_messages) {
        snprintf(media, sizeof media, "Media list: no track, updates: %lu", view->playing_messages);
    } else if (!view->track) {
        snprintf(media, sizeof media, "Media list: on, no track");
    } else {
        pn_place(view->track, place, sizeof place);
        cut_text(title, sizeof title, view->track->title, 31 - (int)strlen(place) - (place[0] ? 7 : 6));
        snprintf(media, sizeof media, "Track%s%s: %s", place[0] ? " " : "", place, title);
    }
    /* seven status lines, then the button labels (T41: the state in the button itself) */
    snprintf(out, capacity, "Hints on cluster: %s (%s)\n%s\n%s\n%s\n%s\nSent %lu, failed %lu%s\n%s\n"
             "Hints: %s\nTrack on cluster: %s\nLanes: %s\nTrack on HUD: %s\n",
             view->enabled ? "on" : "off", view->target, phone, now, road, media, view->sent, view->failed,
             view->shown ? ", shown" : "", view->last_result[0] ? view->last_result : " ",
             view->enabled ? "on" : "off", view->media ? "on" : "off", view->lanes_on ? "on" : "off",
             view->song_on ? "on" : "off");
}
