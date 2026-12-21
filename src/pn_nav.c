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
#define LANE_TILT_FROM  20         /* degrees: a lane angle this far off straight tilts its arrow */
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
    char *arg = b->out[b->count++];
    int n = snprintf(arg, PN_ARG_BYTES, "%x:%x:", (unsigned)b->profile->instance, function);
    int i;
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

/* ISO-8859-15 byte of a character, 0 when it has none */
static unsigned char latin9(unsigned long c)
{
    static const unsigned short swapped[8][2] = { {0xA4, 0x20AC}, {0xA6, 0x160}, {0xA8, 0x161}, {0xB4, 0x17D},
                                                  {0xB8, 0x17E}, {0xBC, 0x152}, {0xBD, 0x153}, {0xBE, 0x178} };
    int i;
    for (i = 0; i < 8; i++) {
        if (c == swapped[i][1])
            return (unsigned char)swapped[i][0];
        if (c == swapped[i][0])
            return 0;
    }
    return c < 0x100 ? (unsigned char)c : 0;
}

/* Cyrillic U+0410..U+044F as Latin, Ukrainian national transliteration (2010); upper case is the first letter
 * capitalised. The letters with a word-start form (Є Ї Й Ю Я) are in cyrillic_start. */
static const char *const g_cyrillic[32] = {
    "a", "b", "v", "h", "d", "e", "zh", "z", "y", "i", "k", "l", "m", "n", "o", "p",
    "r", "s", "t", "u", "f", "kh", "ts", "ch", "sh", "shch", "", "y", "", "e", "iu", "ia" };

static const char *cyrillic(unsigned long c, int word_start, int *upper)
{
    *upper = (c >= 0x400 && c < 0x430) || c == 0x490;
    if (c >= 0x410 && c < 0x450) {
        unsigned k = (unsigned)(c - 0x410) % 32;
        if (word_start && k == 9) return "y";       /* Й */
        if (word_start && k == 30) return "yu";
        if (word_start && k == 31) return "ya";
        return g_cyrillic[k];
    }
    switch (c) {
    case 0x404: case 0x454: return word_start ? "ye" : "ie";
    case 0x406: case 0x456: return "i";
    case 0x407: case 0x457: return word_start ? "yi" : "i";
    case 0x401: case 0x451: return word_start ? "yo" : "io";
    case 0x490: case 0x491: return "g";
    }
    return 0;
}

/* Latin Extended-A U+0100..U+017F without its marks */
static const char g_latin_a[] =
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUu"
    "UuWwYyYZzZzZzs";

/* ISO-8859-15 bytes of one character into out (up to 4), their count: the letter itself where Latin-9 has it, else
 * the letter without its marks, Cyrillic transliterated, typographic quotes and dashes as ASCII; nothing for the
 * rest (the Ukrainian apostrophe U+02BC among them), so a street the 6WB cannot spell loses letters, never turns
 * into "????". Twin of latin_text() in sdk/nbte/nav.py. */
static int latin_text(unsigned long c, int word_start, unsigned char *out)
{
    const char *spelled;
    int upper, n = 0;
    unsigned char b = latin9(c);
    if (c >= 0x20 && c != 0x7F && (c < 0x80 || c >= 0xA0) && b) {
        out[0] = b;
        return 1;
    }
    if (c >= 0x100 && c < 0x180) {
        out[0] = (unsigned char)g_latin_a[c - 0x100];
        return 1;
    }
    if (c == 0x2018 || c == 0x2019) {
        out[0] = '\'';
        return 1;
    }
    if (c == 0x201C || c == 0x201D || c == 0x201E) {
        out[0] = '"';
        return 1;
    }
    if (c == 0x2010 || c == 0x2011 || c == 0x2012 || c == 0x2013 || c == 0x2014 || c == 0x2212) {
        out[0] = '-';
        return 1;
    }
    spelled = cyrillic(c, word_start, &upper);
    for (; spelled && *spelled; spelled++, n++)
        out[n] = (unsigned char)(n == 0 && upper ? *spelled - 'a' + 'A' : *spelled);
    return n;
}

static int is_letter(unsigned long c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0xC0;
}

/* Decimal point, never comma: the 6WB distance font has no comma and the 6WA blanks the whole text. The phone's
 * UTF-8 goes out as ISO-8859-15 (6WB, see latin_text) or UTF-16BE (6WA), at most `limit` characters; control
 * characters are left out. */
static void add_text(struct builder *b, unsigned handle, const char *value, int limit)
{
    unsigned char data[3 + 4 * TEXT_LIMIT + 2], *at = data;
    const unsigned char *in = (const unsigned char *)value;
    unsigned long before = ' ';
    int i = 0;
    put16(&at, handle);
    *at++ = b->profile->utf16 ? 0 : 1;
    while (*in && i < limit) {
        unsigned long c = next_character(&in);
        if (c == ',')
            c = '.';
        if (c < 0x20 || c == 0x7F || c == 0xFFFD)
            continue;
        if (!b->profile->utf16) {
            unsigned char spelled[4];
            int n = latin_text(c, !is_letter(before) && before != '\'' && before != 0x2019 && before != 0x2BC,
                               spelled), k;
            for (k = 0; k < n && i < limit; k++, i++)
                *at++ = spelled[k];
        } else if (c >= 0x10000) {
            put16(&at, (unsigned)(0xD800 + ((c - 0x10000) >> 10)));
            put16(&at, (unsigned)(0xDC00 + ((c - 0x10000) & 0x3FF)));
            i++;
        } else {
            put16(&at, (unsigned)c);
            i++;
        }
        before = c;
    }
    *at++ = 0;
    if (b->profile->utf16)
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

/* A point of the HUD picture kept where it draws: 6wb-hud 120 x 72; the 6WA drops a polygon with x < ~5. The
 * cluster's plane (221 x 158) takes the point as it is. */
static void put_point(unsigned char **at, const struct pn_profile *p, int x, int y)
{
    if (!on_hud(p)) {
        put16(at, (unsigned)x & 0xFFFF);
        put16(at, (unsigned)y & 0xFFFF);
        return;
    }
    if (p->utf16) {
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
    if (p->utf16)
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
 * Drawn in the 6WB plane like the arrows (nbte.nav), then taken to the profile with the scale and offset its
 * straight arrow has against the 6WB one, and moved by the owner's HUD layout like an arrow. The ring is twelve
 * quads (the 6WB fills convex polygons only): grey, and white where the car drives, entering at the bottom and
 * going round anticlockwise (traffic on the right) to the exit, which leaves as a white arm with a head; the
 * exit number stands in the ring. */
#define RING_X 110
#define RING_Y 88
#define RING_OUT 28
#define RING_IN 19
#define RING_SEGMENTS 12
#define ARM_HALF 8
#define HEAD_HALF 17
#define HEAD_FROM 18                /* beyond the ring: where the arm ends and the head starts */
#define HEAD_TIP 38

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
    unsigned char data[6 + 4 * 8], *at = data;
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

/* The 6WB plane -> profile mapping: the straight arrow's tip (point 0) and foot (point 3) give scale and offset. */
static void ring_frame_init(struct ring_frame *r, const struct pn_profile *p, int moved)
{
    const short (*s)[2] = pn_profiles[0].arrows[0].points, (*t)[2] = p->arrows[0].points;
    r->profile = p;
    r->f1000 = (long)(t[3][1] - t[0][1]) * 1000 / (s[3][1] - s[0][1]);
    r->dx1000 = (long)t[0][0] * 1000 - s[0][0] * r->f1000;
    r->dy1000 = (long)t[0][1] * 1000 - s[0][1] * r->f1000;
    r->moved = 0;
    ring_map(r, RING_X, RING_Y, &r->cx, &r->cy);
    r->moved = moved;
}

static void add_roundabout(struct builder *b, const struct pn_hint *hint, int moved)
{
    const struct pn_profile *p = b->profile;
    struct ring_frame r;
    long q[4][2];
    int exit = hint->exit_angle;
    int k, pass, id = 0, x, y, h, w, digits = hint->exit >= 10 ? 2 : 1;
    char number[4];
    ring_frame_init(&r, p, moved);
    while (exit > 180)
        exit -= 360;
    while (exit <= -180)
        exit += 360;
    if (exit > 145)                 /* a U-turn leaves beside the entry, on the left (anticlockwise) */
        exit = -145;
    if (exit < -145)
        exit = -145;
    for (pass = 0; pass < 2; pass++) {          /* grey first, then the way through in white */
        fill(b, pass ? WHITE : GREY);
        for (k = 0; k < RING_SEGMENTS; k++) {
            int from = k * 360 / RING_SEGMENTS, to = from + 360 / RING_SEGMENTS, middle = (from + to) / 2;
            int driven;
            if (middle > 180)
                middle -= 360;
            driven = middle >= exit - 360 / RING_SEGMENTS / 2;
            if (driven != pass)
                continue;
            ring_at(from, RING_OUT, 0, q[0]);
            ring_at(to, RING_OUT, 0, q[1]);
            ring_at(to, RING_IN, 0, q[2]);
            ring_at(from, RING_IN, 0, q[3]);
            ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
        }
    }
    /* the entry from below, the exit arm and its head */
    ring_at(180, RING_IN + 2, -ARM_HALF, q[0]);
    ring_at(180, RING_IN + 2, ARM_HALF, q[1]);
    ring_at(180, RING_OUT + 34, ARM_HALF, q[2]);
    ring_at(180, RING_OUT + 34, -ARM_HALF, q[3]);
    ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
    ring_at(exit, RING_IN + 2, -ARM_HALF, q[0]);
    ring_at(exit, RING_OUT + HEAD_FROM, -ARM_HALF, q[1]);
    ring_at(exit, RING_OUT + HEAD_FROM, ARM_HALF, q[2]);
    ring_at(exit, RING_IN + 2, ARM_HALF, q[3]);
    ring_polygon(b, &r, id++, (const long (*)[2])q, 4);
    ring_at(exit, RING_OUT + HEAD_FROM, -HEAD_HALF, q[0]);
    ring_at(exit, RING_OUT + HEAD_TIP, 0, q[1]);
    ring_at(exit, RING_OUT + HEAD_FROM, HEAD_HALF, q[2]);
    ring_polygon(b, &r, id++, (const long (*)[2])q, 3);
    /* the exit number in the middle, as the twin digits are drawn */
    snprintf(number, sizeof number, "%d", hint->exit > 99 ? 99 : hint->exit);
    h = (int)(22 * r.f1000 / 1000) * (moved ? pn_layout.arrow_size : 100) / 100;
    if (digits == 2)
        h = h * 3 / 4;
    w = digits * glyph_w(h) + (digits - 1) * glyph_gap(h);
    ring_map(&r, RING_X, RING_Y, &x, &y);
    x -= w / 2;
    y -= h / 2;
    for (k = 0; number[k]; k++)
        x += glyph(b, p->plane, (unsigned char)number[k], x, y, h);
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
    ring_frame_init(&r, b->profile, moved);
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
    const struct pn_arrow *arrow = &p->arrows[hint->arrow];
    unsigned char data[6 + 4 * PN_ARROW_POINTS], *at;
    int i;
    int digits = pn_layout.digits && on_hud(p), moved = on_hud(p) && (pn_layout.arrow_x || pn_layout.arrow_y ||
                                                                        pn_layout.arrow_size != 100);
    int cx = 0, cy = 0;
    if (text_only) {
        if (digits) {
            add_digits(b, hint);
            return;
        }
        add_text(b, p->distance, hint->distance, TEXT_LIMIT);
        add_text(b, p->unit, hint->unit, UNIT_LIMIT);
        return;
    }
    if (moved) {                     /* scale around the middle of the arrow's box, then move */
        int x0 = 10000, x1 = -10000, y0 = 10000, y1 = -10000;
        for (i = 0; i < arrow->count; i++) {
            x0 = arrow->points[i][0] < x0 ? arrow->points[i][0] : x0;
            x1 = arrow->points[i][0] > x1 ? arrow->points[i][0] : x1;
            y0 = arrow->points[i][1] < y0 ? arrow->points[i][1] : y0;
            y1 = arrow->points[i][1] > y1 ? arrow->points[i][1] : y1;
        }
        cx = (x0 + x1) / 2;
        cy = (y0 + y1) / 2;
    }
    at = data; put16(&at, p->plane);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    at = data; put16(&at, p->plane); *at++ = 0;
    add(b, LINE_WIDTH, data, 3);
    if (hint->camera) {
        add_camera(b, moved);
        goto shown;
    }
    if (hint->exit > 0) {
        add_roundabout(b, hint, moved);
        goto shown;
    }
    at = data; put16(&at, p->plane); *at++ = WHITE;
    add(b, FILL_COLOR, data, 3);
    at = data; put16(&at, p->plane); put16(&at, 0); *at++ = FILLED; *at++ = arrow->count;
    for (i = 0; i < arrow->count; i++) {
        if (moved) {
            put_point(&at, p, cx + (arrow->points[i][0] - cx) * pn_layout.arrow_size / 100 + pn_layout.arrow_x,
                      cy + (arrow->points[i][1] - cy) * pn_layout.arrow_size / 100 + pn_layout.arrow_y);
            continue;
        }
        put16(&at, (unsigned)arrow->points[i][0] & 0xFFFF);
        put16(&at, (unsigned)arrow->points[i][1] & 0xFFFF);
    }
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
shown:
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

/* The lane cells (6WB, cluster and HUD alike): 0x23 and 0x24 sit in the same place under the turn picture.
 * Facts measured on a car (F33, 6WB + HUD), not by us: the cluster's lane row is 283 x 40 in its own coordinates;
 * the HUD's is 184 x 17 but drawn at y 73-89 (the coordinates go on below the 120 x 72 picture); both are centred
 * under the picture. The 6WB fills polygons only (LineWidth / outline style draw nothing), and a slanted edge
 * touching row 0 of the cluster's row loses its top rows, so nothing starts at y 0 there. */
#define LANE_CELL_A 0x24
#define LANE_CELL_B 0x23

struct lane_geometry {
    int width, top;                /* the cell's drawable width; y of the arrows' tips */
    int arrow_w, arrow_h, pitch;   /* one lane arrow, and the step from one to the next */
};

static const struct lane_geometry cluster_lanes = { 283, 4, 20, 32, 30 };
static const struct lane_geometry hud_lanes = { 184, 74, 10, 14, 16 };

/* An up arrow for one lane, left edge at x; tilt -1 leans it left, 1 right (the head moves, the foot stays). */
static int lane_arrow(unsigned char *at, const struct lane_geometry *g, int x, int tilt)
{
    int w = g->arrow_w, h = g->arrow_h, head = h * 2 / 5, half = w / 5, i;
    int shape[7][2] = { {w / 2, 0}, {w, head}, {w / 2 + half, head}, {w / 2 + half, h}, {w / 2 - half, h},
                        {w / 2 - half, head}, {0, head} };
    unsigned char *start = at;
    for (i = 0; i < 7; i++) {
        int px = x + shape[i][0] + tilt * (h - shape[i][1]) * w / (2 * h);
        put16(&at, (unsigned)px & 0xFFFF);
        put16(&at, (unsigned)(g->top + shape[i][1]));
    }
    return (int)(at - start);
}

/* Empties `cell` and draws the row into it: the way to go filled white (palette 4; orange at night), lanes not to
 * take filled grey (3; dark red at night). Good and preferred look the same: the 6WB has no outlines to tell them
 * apart, and a third colour would be guesswork. */
static void lane_row(struct builder *b, unsigned cell, const struct lane_geometry *g, const struct pn_lane_set *lanes)
{
    unsigned char data[8 + 4 * 7], *at;
    int count = lanes->count < PN_LANES ? lanes->count : PN_LANES, k;
    int x = (g->width - (count * g->pitch - (g->pitch - g->arrow_w))) / 2;
    at = data; put16(&at, cell);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    for (k = 0; k < count; k++) {
        const struct pn_lane *lane = &lanes->lanes[k];
        int direction = lane->has_highlight ? lane->highlight : lane->angle_count ? lane->angles[0] : 0;
        int tilt = direction >= LANE_TILT_FROM ? 1 : direction <= -LANE_TILT_FROM ? -1 : 0;
        at = data; put16(&at, cell); *at++ = lane->status == PN_LANE_NOT_GOOD ? GREY : WHITE;
        add(b, FILL_COLOR, data, 3);
        at = data; put16(&at, cell); put16(&at, (unsigned)k); *at++ = FILLED; *at++ = 7;
        at += lane_arrow(at, g, x + k * g->pitch, tilt);
        add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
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
    static const char *const texts[PN_ARROW_COUNT] = { "straight", "slight right", "right", "slight left", "left",
                                                       "U-turn" };
    return arrow >= 0 && arrow < PN_ARROW_COUNT ? texts[arrow] : "?";
}

/* UTF-8 to Latin-1 for the HMI pad, at most `characters` characters; control characters and letters past U+00FF
 * become '?'. */
static size_t latin1_text(char *out, size_t capacity, const char *text, int characters)
{
    const unsigned char *in = (const unsigned char *)text;
    size_t n = 0;
    while (*in && characters-- > 0 && n + 1 < capacity) {
        unsigned long c = next_character(&in);
        out[n++] = (char)(c < 0x20 || c == 0x7F || c > 0xFF ? '?' : c);
    }
    out[n] = 0;
    return n;
}

void pn_tile(const struct pn_hint *hint, char *out, size_t capacity)
{
    char line[64], road[PN_TILE_ROOM + 1];
    const char *picture;
    size_t n;
    if (!hint) {
        snprintf(out, capacity, "none\nNo route\n");
        return;
    }
    picture = hint->camera ? "camera" : hint->exit ? "roundabout"
              : pn_arrow_names[hint->arrow >= 0 && hint->arrow < PN_ARROW_COUNT ? hint->arrow : 0];
    n = latin1_text(line, sizeof line, hint->distance, PN_TILE_ROOM);
    if (hint->unit && n + 1 < PN_TILE_ROOM)
        n += (size_t)snprintf(line + n, sizeof line - n, " %s", hint->unit);
    if (hint->road[0] && n + 2 < PN_TILE_ROOM && n + 2 < sizeof line) {
        latin1_text(road, sizeof road, hint->road, PN_TILE_ROOM - (int)n - 2);
        snprintf(line + n, sizeof line - n, "  %s", road);
    }
    line[PN_TILE_ROOM] = 0;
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
    } else if (!view->track) {
        snprintf(media, sizeof media, "Media list: on, no track");
    } else {
        pn_place(view->track, place, sizeof place);
        cut_text(title, sizeof title, view->track->title, 31 - (int)strlen(place) - (place[0] ? 7 : 6));
        snprintf(media, sizeof media, "Track%s%s: %s", place[0] ? " " : "", place, title);
    }
    /* seven status lines, then the two button labels (T41: the state in the button itself) */
    snprintf(out, capacity, "Hints on cluster: %s (%s)\n%s\n%s\n%s\n%s\nSent %lu, failed %lu%s\n%s\n"
             "Hints: %s\nTrack on cluster: %s\n",
             view->enabled ? "on" : "off", view->target, phone, now, road, media, view->sent, view->failed,
             view->shown ? ", shown" : "", view->last_result[0] ? view->last_result : " ",
             view->enabled ? "on" : "off", view->media ? "on" : "off");
}
