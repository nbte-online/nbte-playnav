/* pn_waze.c - see pn_waze.h. */
#include "pn_waze.h"
#include "qnxmini.h"            /* memset, memcpy on both builds */
#include "pn_glyphs.h"

#define REF_W 1440
#define REF_H 540
#define MAX_W 900                  /* the search area of a card, frames up to 1920 wide */
#define MAX_H 320
#define MAX_PIECES 160
#define MAX_GLYPHS 48
#define INK 100                    /* soft ink (0..255) that counts as ink */
#define BG_NEAR 16                 /* luma this close to the background is background */
#define GREY 90                    /* ink is grey: max - min channel below this */
#define CELL (PN_GLYPH_W * PN_GLYPH_H)
#define NUMBER_GATE 60             /* mean digit score (per cent) a distance needs */
#define ROAD_GATE 55

struct box { int x0, y0, x1, y1, area, id; };  /* inclusive; id = the piece number in g_piece */

struct glyph {
    struct box box;
    int parts;                     /* pieces joined into it: 2 for a dotted i or j, an accented letter */
    int dot;                       /* the joined piece is a small one wholly above the rest (i, j, ї) */
    int marks;                     /* small pieces wholly above the body: a dot, an accent, a diaeresis's two */
    struct box body;               /* the glyph without those marks */
    int best[3], score[3];         /* best template and score: any script, not Cyrillic, not Latin */
};

struct area {                      /* the part of the frame a card is looked for in */
    const struct pn_frame *frame;
    int x, y, w, h;
    int bg, light_ink;
};

static unsigned char g_ink[MAX_W * MAX_H];      /* soft ink of the area */
static unsigned short g_piece[MAX_W * MAX_H];   /* piece number + 1, 0 = no ink */
static int g_stack[MAX_W * MAX_H];
static struct box g_boxes[MAX_PIECES];
static int g_box_count;

/* ---- pixels ------------------------------------------------------------------------------------------------- */

static int luma_at(const struct pn_frame *f, int x, int y, int *grey_spread)
{
    const unsigned char *p = f->data + (long)y * f->stride + (long)x * (f->pixels == PN_PIXELS_RGB ? 3 : 4);
    int r = f->pixels == PN_PIXELS_RGB ? p[0] : p[2], g = p[1], b = f->pixels == PN_PIXELS_RGB ? p[2] : p[0];
    int high = r > g ? (r > b ? r : b) : (g > b ? g : b), low = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (grey_spread)
        *grey_spread = high - low;
    return (r * 299 + g * 587 + b * 114) / 1000;
}

static int scale_x(const struct pn_frame *f, int x) { return (x * f->width + REF_W / 2) / REF_W; }
static int scale_y(const struct pn_frame *f, int y) { return (y * f->height + REF_H / 2) / REF_H; }

/* Integer square root: no floating point, the QNX build has no soft-float helpers (__aeabi_i2d...). */
static int root(int v)
{
    int r = 0, bit = 1 << 30;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else
            r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* The median luma of a grid over the rectangle and the share of samples within `near` of it, per cent. */
static int background(const struct pn_frame *f, int x0, int y0, int x1, int y1, int near, int *share)
{
    int histogram[256] = { 0 }, count = 0, x, y, seen = 0, median = 0, close = 0;
    for (y = y0; y <= y1; y += 5)
        for (x = x0; x <= x1; x += 5, count++)
            histogram[luma_at(f, x, y, 0)]++;
    for (median = 0; median < 255 && (seen += histogram[median]) * 2 < count; median++)
        ;
    for (x = 0; x < 256; x++)
        if (x >= median - near && x <= median + near)
            close += histogram[x];
    *share = count ? close * 100 / count : 0;
    return median;
}

/* ---- the card ----------------------------------------------------------------------------------------------- */

static int is_background(const struct area *a, int x, int y)
{
    int spread, luma = luma_at(a->frame, x, y, &spread);
    return spread < GREY && luma >= a->bg - BG_NEAR && luma <= a->bg + BG_NEAR;
}

/* The run of columns (rows) of the area through `through` where most pixels are background; ink inside the card
 * (the arrow's stem, a letter) breaks it for fewer than `bridge` columns, the map beyond its edge for more. */
static int card_span(const struct area *a, int columns, int across0, int across1, int through, int bridge,
                     int *from, int *to)
{
    int length = columns ? a->w : a->h, i, k, start = -1, last = -1;
    for (i = 0; i < length; i++) {
        int hits = 0, total = 0;
        for (k = across0; k <= across1; k += 3, total++)
            hits += columns ? is_background(a, a->x + i, a->y + k) : is_background(a, a->x + k, a->y + i);
        if (!total || hits * 100 < total * 55)
            continue;
        if (start < 0 || i - last > bridge) {
            if (start >= 0 && start <= through && last >= through)
                break;
            start = i;
        }
        last = i;
    }
    *from = start, *to = last;
    return start >= 0 && start <= through && last >= through;
}

/* The card around the nominal one (reference coordinates): background and its edges, 1 when it is a card. With
 * `dock` the search starts right of the CarPlay dock, which may be as dark as the card. */
static int find_card(const struct pn_frame *f, int layout, int nx, int ny, int nw, int nh, int dock,
                     struct area *a, struct pn_waze_card *card)
{
    int share, left, right, top, bottom, slide = scale_x(f, 70);
    a->frame = f;
    a->bg = background(f, scale_x(f, nx + 30), scale_y(f, ny + 24), scale_x(f, nx + nw - 30),
                       scale_y(f, ny + nh - 24), layout == 0 ? 20 : 40, &share);
    if (layout == 0 ? a->bg > 40 || share < 55 : share < 60 || (a->bg > 115 && a->bg < 135))
        return 0;
    a->light_ink = a->bg < 128;
    a->x = scale_x(f, nx) - slide;
    a->y = scale_y(f, ny) - scale_y(f, 12);
    if (dock && layout == 0 && a->x < scale_x(f, 102))
        a->x = scale_x(f, 102);
    if (a->x < 0)
        a->x = 0;
    if (a->y < 0)
        a->y = 0;
    a->w = scale_x(f, nw) + 2 * slide;
    a->h = scale_y(f, nh) + scale_y(f, 60);
    if (a->x + a->w > f->width)
        a->w = f->width - a->x;
    if (a->y + a->h > f->height)
        a->h = f->height - a->y;
    if (a->w > MAX_W || a->h > MAX_H)
        return 0;
    if (!card_span(a, 1, scale_y(f, 12), scale_y(f, nh), scale_x(f, nw / 2) + slide, scale_x(f, 40), &left, &right)
            || !card_span(a, 0, left, right, scale_y(f, nh / 2), scale_y(f, 30), &top, &bottom))
        return 0;
    if (right - left < scale_x(f, 300) || bottom - top < scale_y(f, 60))   /* a card without a street is low */
        return 0;
    card->x = a->x + left;
    card->y = a->y + top;
    card->width = right - left + 1;
    card->height = bottom - top + 1;
    return 1;
}

/* ---- ink and its pieces ------------------------------------------------------------------------------------- */

static void make_ink(const struct area *a, const struct pn_waze_card *card)
{
    int inset_x = scale_x(a->frame, 10), inset_y = scale_y(a->frame, 6), x, y;
    int span = a->light_ink ? 255 - a->bg : a->bg;
    if (span < 64)
        span = 64;
    memset(g_ink, 0, sizeof g_ink);
    for (y = card->y + inset_y; y < card->y + card->height - inset_y; y++)
        for (x = card->x + inset_x; x < card->x + card->width - inset_x; x++) {
            int spread, luma = luma_at(a->frame, x, y, &spread);
            int v = (a->light_ink ? luma - a->bg : a->bg - luma) * 255 / span;
            if (spread >= GREY || v < 0)
                v = 0;
            g_ink[(y - a->y) * MAX_W + (x - a->x)] = (unsigned char)(v > 255 ? 255 : v);
        }
}

/* One 8-connected piece from (x, y): its box; it touches the inset border = map seen through a corner. */
static struct box flood(int x, int y, int number, int w, int h)
{
    struct box b = { x, y, x, y, 0, number };
    int top = 0, dx, dy;
    g_stack[top++] = y * MAX_W + x;
    g_piece[y * MAX_W + x] = (unsigned short)number;
    while (top) {
        int at = g_stack[--top], px = at % MAX_W, py = at / MAX_W;
        b.area++;
        if (px < b.x0) b.x0 = px;
        if (px > b.x1) b.x1 = px;
        if (py < b.y0) b.y0 = py;
        if (py > b.y1) b.y1 = py;
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = px + dx, ny = py + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    continue;
                if (g_ink[ny * MAX_W + nx] >= INK && !g_piece[ny * MAX_W + nx]) {
                    g_piece[ny * MAX_W + nx] = (unsigned short)number;
                    g_stack[top++] = ny * MAX_W + nx;
                }
            }
    }
    return b;
}

static void find_pieces(const struct area *a, const struct pn_waze_card *card)
{
    int x, y, x0 = card->x - a->x, y0 = card->y - a->y, x1 = x0 + card->width, y1 = y0 + card->height;
    int edge_x = scale_x(a->frame, 10), edge_y = scale_y(a->frame, 6), id = 0;
    memset(g_piece, 0, sizeof g_piece);
    g_box_count = 0;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            struct box b;
            if (g_ink[y * MAX_W + x] < INK || g_piece[y * MAX_W + x])
                continue;
            b = flood(x, y, id < 0xFFFE ? ++id : id, a->w, a->h);
            if (b.area < 4 || b.x0 <= x0 + edge_x || b.x1 >= x1 - 1 - edge_x || b.y0 <= y0 + edge_y
                    || b.y1 >= y1 - 1 - edge_y || g_box_count == MAX_PIECES)
                continue;
            g_boxes[g_box_count++] = b;
        }
}

static int piece_at(const struct box *b, int x, int y)
{
    return x >= b->x0 && x <= b->x1 && y >= b->y0 && y <= b->y1 && g_piece[y * MAX_W + x] == b->id;
}

/* ---- glyphs ------------------------------------------------------------------------------------------------- */

static void cell_of(const struct box *b, int *cell)
{
    int w = b->x1 - b->x0 + 1, h = b->y1 - b->y0 + 1, cx, cy, x, y;
    for (cy = 0; cy < PN_GLYPH_H; cy++)
        for (cx = 0; cx < PN_GLYPH_W; cx++) {
            int x0 = cx * w / PN_GLYPH_W, x1 = (cx + 1) * w / PN_GLYPH_W;
            int y0 = cy * h / PN_GLYPH_H, y1 = (cy + 1) * h / PN_GLYPH_H, sum = 0, n = 0;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (y = y0; y < y1; y++)
                for (x = x0; x < x1; x++, n++)
                    sum += g_ink[(b->y0 + y) * MAX_W + b->x0 + x];
            cell[cy * PN_GLYPH_W + cx] = sum / n;
        }
}

/* Correlation of a cell with a template, per mille. Integers only: centred values are within +-255, so the sums
 * over the 192 cells stay below 2^24. */
static int correlation(const int *cell, const unsigned char *t)
{
    int sc = 0, st = 0, mc, mt, scc = 0, stt = 0, sct = 0, d, i;
    for (i = 0; i < CELL; i++) {
        sc += cell[i];
        st += t[i];
    }
    mc = (sc + CELL / 2) / CELL;
    mt = (st + CELL / 2) / CELL;
    for (i = 0; i < CELL; i++) {
        int a = cell[i] - mc, b = t[i] - mt;
        scc += a * a;
        stt += b * b;
        sct += a * b;
    }
    d = root(scc) * root(stt);
    while (d > 2000000) {          /* keep 1000 * sct within 31 bits; |sct| <= d */
        d >>= 1;
        sct /= 2;
    }
    return d > 0 ? 1000 * sct / d : 0;
}

static int difference(int a, int b) { return a > b ? a - b : b - a; }

/* Score (per mille) of the glyph in `b` as template `t`; cap <= 0: shape only, no place on the line. */
static int glyph_score(const struct box *b, const int *cell, const struct pn_glyph *t, int cap, int cap_top)
{
    int w = b->x1 - b->x0 + 1, h = b->y1 - b->y0 + 1;
    int score = correlation(cell, t->cell) - difference(w * 100 / h, t->aspect) * 4;
    if (cap > 0)
        score -= difference(h * 100 / cap, t->height) * 5 + difference((b->y0 - cap_top) * 100 / cap, t->top) * 5;
    return score;
}

static int script_of(const char *text)
{
    unsigned char c = (unsigned char)text[0];
    if (c >= 0xD0)
        return 2;                                  /* Cyrillic */
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');    /* 1 Latin, 0 digits and signs */
}

/* The best template of a table for each of: any script, not Cyrillic, not Latin. */
static void match(struct glyph *g, const struct pn_glyph *table, int count, int cap, int cap_top)
{
    int cell[CELL], i, k;
    cell_of(&g->box, cell);
    for (k = 0; k < 3; k++)
        g->best[k] = -1, g->score[k] = -100000;
    for (i = 0; i < count; i++) {
        int score = glyph_score(&g->box, cell, &table[i], cap, cap_top), script = script_of(table[i].text);
        for (k = 0; k < 3; k++)
            if (score > g->score[k] && !(k == 1 && script == 2) && !(k == 2 && script == 1))
                g->best[k] = i, g->score[k] = score;
    }
    for (k = 1; k < PN_GLYPH_H - 1; k++) {         /* an i: the dot apart from the stem */
        int most = 0;
        for (i = 0; i < PN_GLYPH_W; i++)
            if (cell[k * PN_GLYPH_W + i] > most)
                most = cell[k * PN_GLYPH_W + i];
        if (most < 64)
            return;
    }
    if ((g->box.x1 - g->box.x0 + 1) * 100 <= (g->box.y1 - g->box.y0 + 1) * 30)
        for (i = 0; i < count; i++)                /* a bare bar has no shape to correlate: it is I (or l) */
            if (!strcmp(table[i].text, "I"))
                for (k = 0; k < 2; k++)
                    g->best[k] = i, g->score[k] = 900;
}

static void sort_by_left(struct glyph *g, int n)
{
    int i, k;
    for (i = 1; i < n; i++) {
        struct glyph moving = g[i];
        for (k = i; k > 0 && g[k - 1].box.x0 > moving.box.x0; k--)
            g[k] = g[k - 1];
        g[k] = moving;
    }
}

/* Glyphs from the pieces inside the band, left to right; a piece over or under another (a dot, an accent) joins
 * it. */
static int glyphs_in(int x0, int x1, int y0, int y1, struct glyph *out)
{
    int n = 0, i, k;
    for (i = 0; i < g_box_count && n < MAX_GLYPHS; i++) {
        const struct box *b = &g_boxes[i];
        int middle = (b->y0 + b->y1) / 2;
        if (b->x0 >= x0 && b->x1 <= x1 && middle >= y0 && middle <= y1)
            out[n].box = out[n].body = *b, out[n].parts = 1, out[n].dot = out[n].marks = 0, n++;
    }
    sort_by_left(out, n);
    for (i = 0; i + 1 < n; i++) {
        struct box *a = &out[i].box, *b = &out[i + 1].box;
        int overlap = (a->x1 < b->x1 ? a->x1 : b->x1) - b->x0 + 1;
        int narrow = a->x1 - a->x0 < b->x1 - b->x0 ? a->x1 - a->x0 + 1 : b->x1 - b->x0 + 1;
        if (overlap * 2 >= narrow) {
            const struct box *upper = a->y1 < b->y1 ? a : b, *lower = upper == a ? b : a;
            out[i].dot = upper->y1 < lower->y0 && (upper->y1 - upper->y0 + 1) * 3 <= lower->y1 - lower->y0 + 1
                         && (upper->x1 - upper->x0) * 2 <= (lower->x1 - lower->x0) * 3 + 2;
            out[i].parts += out[i + 1].parts;
            if (out[i].body.y1 < out[i + 1].body.y0 || out[i + 1].body.y1 < out[i].body.y0) {
                struct box *top = out[i].body.y1 < out[i + 1].body.y0 ? &out[i].body : &out[i + 1].body;
                struct box *low = top == &out[i].body ? &out[i + 1].body : &out[i].body;
                if (top->area * 2 < low->area && top->y1 - top->y0 < low->y1 - low->y0) {
                    out[i].marks += 1 + out[i + 1].marks;
                    out[i].body = *low;
                }
            }
            if (b->x1 > a->x1) a->x1 = b->x1;
            if (b->y0 < a->y0) a->y0 = b->y0;
            if (b->y1 > a->y1) a->y1 = b->y1;
            a->area += b->area;
            for (k = i + 1; k + 1 < n; k++)
                out[k] = out[k + 1];
            n--, i--;
        }
    }
    return n;
}

/* ---- the distance ------------------------------------------------------------------------------------------- */

static const char *unit_of(const char *text)
{
    static const char *const units[][2] = { { "m", "m" }, { "km", "km" }, { "ft", "ft" }, { "mi", "mi" },
                                            { "\320\274", "m" }, { "\320\272\320\274", "km" } };
    unsigned i;
    for (i = 0; i < sizeof units / sizeof units[0]; i++)
        if (!strcmp(text, units[i][0]))
            return units[i][1];
    return 0;
}

/* Digits, at most one separator, then the unit; 0 when the line is anything else. */
static int read_distance(struct glyph *g, int n, struct pn_waze_card *card)
{
    int cap = 0, top = 0, base = 0, i, at = 0, separators = 0, digits = 0, sum = 0, spaced = 0;
    char unit[16] = "";
    for (i = 0; i < n; i++)
        if (g[i].box.y1 - g[i].box.y0 + 1 > cap)
            cap = g[i].box.y1 - g[i].box.y0 + 1, top = g[i].box.y0;
    for (i = 0; i < n; i++)                        /* the baseline of the digits: a comma hangs below it */
        if ((g[i].box.y1 - g[i].box.y0 + 1) * 100 >= cap * 70 && g[i].box.y1 > base)
            base = g[i].box.y1;
    for (i = 0; i < n && cap > 8; i++) {
        const struct box *b = &g[i].box;
        int h = b->y1 - b->y0 + 1;
        if (digits && b->x0 - g[i - 1].box.x1 > cap * 2 / 5)
            spaced = 1;                            /* "0 m": past the space only the unit; a 1's side bearings
                                                      leave it up to a third of the height from the next digit */
        if (h * 100 >= cap * 70 && b->y0 <= top + cap / 8 && !unit[0] && !spaced && at < PN_DISTANCE_BYTES - 1) {
            match(&g[i], pn_number_glyphs, 10, 0, 0);
            card->distance[at++] = pn_number_glyphs[g[i].best[0]].text[0];
            sum += g[i].score[0], digits++;
        } else if (h * 100 < cap * 55 && (b->x1 - b->x0 + 1) * 100 < cap * 30 && digits && !unit[0] && !separators
                   && b->y0 >= base - cap / 2
                   && at < PN_DISTANCE_BYTES - 1) {
            card->distance[at++] = '.', separators++;
        } else if (digits && strlen(unit) < 8) {
            match(&g[i], pn_unit_glyphs, (int)(sizeof pn_unit_glyphs / sizeof pn_unit_glyphs[0]), 0, 0);
            snprintf(unit + strlen(unit), sizeof unit - strlen(unit), "%s", pn_unit_glyphs[g[i].best[0]].text);
            sum += g[i].score[0], digits++;
        } else {
            return 0;
        }
    }
    card->distance[at] = 0;
    card->unit = unit_of(unit);
    card->distance_score = digits ? sum / digits / 10 : 0;
    return card->unit && at && card->distance[at - 1] != '.' && card->distance_score >= NUMBER_GATE;
}

/* ---- the street --------------------------------------------------------------------------------------------- */

static int median_bottom(const struct glyph *g, int n)
{
    int bottoms[MAX_GLYPHS], i, k;
    for (i = 0; i < n; i++) {
        int v = g[i].box.y1;
        for (k = i; k > 0 && bottoms[k - 1] > v; k--)
            bottoms[k] = bottoms[k - 1];
        bottoms[k] = v;
    }
    return bottoms[n / 2];
}

static int is_lower(const char *text) { return (text[0] >= 'a' && text[0] <= 'z'); }
static int is_upper(const char *text) { return (text[0] >= 'A' && text[0] <= 'Z'); }

/* A Latin letter under `marks` small pieces: a stem under a dot is i; vowels take an acute (Spanish), or a
 * diaeresis under two; n takes a tilde. */
static const char *accented(const char *text, int marks)
{
    static const char *const plain[] = { "a", "e", "i", "o", "u", "n", "A", "E", "I", "O", "U", "N" };
    static const char *const acute[] = { "\303\241", "\303\251", "\303\255", "\303\263", "\303\272",
                                         "\303\261", "\303\201", "\303\211", "\303\215", "\303\223",
                                         "\303\232", "\303\221" };
    static const char *const twice[] = { "\303\244", "\303\253", "\303\257", "\303\266", "\303\274" };
    unsigned i;
    if (!strcmp(text, "l") || !strcmp(text, "1") || !strcmp(text, "t") || !strcmp(text, "|")
            || !strcmp(text, "j") || !strcmp(text, "i"))
        return text[0] == 'j' ? "j" : "i";
    if (!strcmp(text, "I"))
        return marks == 2 ? "\303\257" : "i";
    for (i = 0; i < sizeof plain / sizeof plain[0]; i++)
        if (!strcmp(text, plain[i]))
            return marks == 2 && i < 5 ? twice[i] : acute[i];
    return text;
}

/* Whether the bar g[i], read as I, is an l. A capital I inside a word follows only capitals ("RIO"), so after a
 * small letter, or after a capital with small letters next ("EIs", "AIacant"), it is l. At a word's start it is l
 * before an apostrophe ("I'Institut") and in the articles la, las, les, los, lo. */
static int l_not_i(const struct glyph *g, int n, int i, int k, int cap)
{
#define TEXT(j) pn_street_glyphs[g[j].best[k]].text
#define JOINED(a, b) (g[b].box.x0 - g[a].box.x1 <= cap / 3)
    int before = i > 0 && JOINED(i - 1, i), after = i + 1 < n && JOINED(i, i + 1), end = i + 1, length;
    if (before && (is_lower(TEXT(i - 1)) || g[i - 1].marks))   /* a dotted stem is i, small */
        return 1;
    if (before && is_upper(TEXT(i - 1)))
        return after && is_lower(TEXT(i + 1));
    if (before || !after)
        return 0;
    if (TEXT(i + 1)[0] == '\'')
        return 1;
    while (end < n && JOINED(end - 1, end) && is_lower(TEXT(end)))
        end++;
    if (end < n && JOINED(end - 1, end))
        return 0;
    length = end - i;
    if (length == 2)
        return TEXT(i + 1)[0] == 'a' || TEXT(i + 1)[0] == 'o';
    if (length == 3 && TEXT(i + 2)[0] == 's')
        return TEXT(i + 1)[0] == 'a' || TEXT(i + 1)[0] == 'e' || TEXT(i + 1)[0] == 'o';
    return 0;
#undef TEXT
#undef JOINED
}

/* One reading of the street line with the capital height `cap` from `cap_top`: Latin or Cyrillic for the whole
 * line, whichever fits better; a gap wider than a third of the capital is a space. The mean score, per cent. */
static int street_pass(struct glyph *g, int n, int cap, int cap_top, char *out, int capacity)
{
    int count = (int)(sizeof pn_street_glyphs / sizeof pn_street_glyphs[0]), i, latin = 0, cyrillic = 0, k, at = 0;
    for (i = 0; i < n; i++) {
        match(&g[i], pn_street_glyphs, count, cap, cap_top);
        if (g[i].marks) {                          /* Latin has no accented templates: the letter under it */
            struct glyph body = g[i];
            body.box = g[i].body;
            match(&body, pn_street_glyphs, count, cap, cap_top);
            g[i].best[1] = body.best[1], g[i].score[1] = body.score[1];
        }
        latin += g[i].score[1], cyrillic += g[i].score[2];
    }
    k = latin >= cyrillic ? 1 : 2;
    for (i = 0; i < n; i++) {
        const char *text = pn_street_glyphs[g[i].best[k]].text;
        int length;
        if (i && g[i].box.x0 - g[i - 1].box.x1 > cap / 3 && at + 1 < capacity)
            out[at++] = ' ';
        if (k == 2 && g[i].parts == 2 && g[i].dot && (!strcmp(text, "I") || !strcmp(text, "l")
                                                       || !strcmp(text, "1") || !strcmp(text, "|")))
            text = "\321\226";                     /* a stem under a dot in a Cyrillic line: Ukrainian i */
        else if (k == 1 && g[i].marks)
            text = accented(text, g[i].marks);
        else if (!strcmp(text, "I") && k == 1 && l_not_i(g, n, i, k, cap))
            text = "l";                            /* I and l look alike: the word around it decides */
        if (k == 1 && !strcmp(text, "p") && g[i].box.y1 <= cap_top + cap - 1 + cap / 10)
            text = "P";                            /* a p ends below the line: on the line it is P */
        length = (int)strlen(text);
        if (at + length >= capacity)
            break;
        memcpy(out + at, text, (size_t)length);
        at += length;
    }
    out[at] = 0;
    return n ? (k == 1 ? latin : cyrillic) / n / 10 : 0;
}

/* One street line: its top is the capital's top, or, when the line has only small letters, the x height's.
 * The text into `out`; the score, 0 when unread. */
static int read_street_line(struct glyph *g, int n, char *out, int capacity)
{
    char first[PN_TEXT_BYTES], second[PN_TEXT_BYTES];
    int base, top = 1 << 30, i, x_height = 75, one, two;
    out[0] = 0;
    if (n < 2)
        return 0;
    base = median_bottom(g, n);
    for (i = 0; i < n; i++)                        /* the bodies' top: an accent stands above the capitals */
        if (g[i].body.y0 < top)
            top = g[i].body.y0;
    for (i = 0; i < (int)(sizeof pn_street_glyphs / sizeof pn_street_glyphs[0]); i++)
        if (!strcmp(pn_street_glyphs[i].text, "x"))
            x_height = pn_street_glyphs[i].height;
    one = street_pass(g, n, base - top + 1, top, first, sizeof first);
    two = street_pass(g, n, (base - top + 1) * 100 / x_height, base + 1 - (base - top + 1) * 100 / x_height,
                      second, sizeof second);
    snprintf(out, (size_t)capacity, "%s", one >= two ? first : second);
    return one >= two ? one : two;
}

/* A road shield (a yellow plate such as CV-821) is coloured, the street white: a piece mostly of saturated
 * pixels is the shield or a part of it, not text. */
static const struct area *g_area;
static int is_shield(const struct box *b)
{
    int x, y, ink = 0, coloured = 0, spread;
    for (y = b->y0; y <= b->y1; y++)
        for (x = b->x0; x <= b->x1; x++)
            if (piece_at(b, x, y)) {
                ink++;
                luma_at(g_area->frame, g_area->x + x, g_area->y + y, &spread);
                coloured += spread > 70;
            }
    return coloured * 2 > ink;
}

/* The street under the distance: one line or two (a long name wraps), a road shield before it skipped. The lines
 * come from the pieces taller than half the tallest one; dots and accents above them join their line. */
static void read_street(const struct area *a, int left, int right, int top, int bottom, struct pn_waze_card *card)
{
    struct glyph line[MAX_GLYPHS];
    int bands[2][2], count = 0, tallest = 0, i, k, total = 0, glyphs = 0, at = 0;
    char text[PN_TEXT_BYTES];
    card->road[0] = 0, card->road_score = 0;
    g_area = a;
    for (i = 0; i < g_box_count; i++) {
        const struct box *b = &g_boxes[i];
        if (b->x0 >= left && b->x1 <= right && b->y0 >= top && b->y1 <= bottom && !is_shield(b)
                && b->y1 - b->y0 + 1 > tallest)
            tallest = b->y1 - b->y0 + 1;
    }
    for (k = 0; k < 2 && tallest; k++) {           /* each line from the next tall piece down */
        int y0 = 1 << 30, y1, grew = 1;
        for (i = 0; i < g_box_count; i++) {
            const struct box *b = &g_boxes[i];
            if (b->x0 >= left && b->x1 <= right && b->y0 >= top && b->y1 <= bottom && !is_shield(b)
                    && (b->y1 - b->y0 + 1) * 2 > tallest && b->y0 < y0)
                y0 = b->y0;
        }
        if (y0 == 1 << 30)
            break;
        y1 = y0 + tallest - 1;
        while (grew) {
            grew = 0;
            for (i = 0; i < g_box_count; i++) {
                const struct box *b = &g_boxes[i];
                if (b->x0 >= left && b->x1 <= right && b->y1 <= bottom && !is_shield(b)
                        && (b->y1 - b->y0 + 1) * 2 > tallest && b->y0 <= y1 && b->y1 > y1)
                    y1 = b->y1, grew = 1;
            }
        }
        bands[count][0] = y0 - tallest / 3, bands[count][1] = y1, count++;
        top = y1 + 1;
    }
    for (k = 0; k < count; k++) {
        int n = glyphs_in(left, right, bands[k][0], bands[k][1], line), score, keep = 0;
        for (i = 0; i < n; i++)                    /* the shield's own pieces and the strip's icon stay out */
            if (!is_shield(&line[i].box))
                line[keep++] = line[i];
        if (keep < 2)
            continue;
        score = read_street_line(line, keep, text, sizeof text);
        if (score < ROAD_GATE)
            return;                                /* a line unread: no street rather than half of one */
        if (at && at + 1 < (int)sizeof card->road)
            card->road[at++] = ' ';
        at += snprintf(card->road + at, sizeof card->road - (size_t)at, "%s", text);
        if (at >= (int)sizeof card->road)
            at = (int)sizeof card->road - 1;
        total += score * keep, glyphs += keep;
    }
    card->road_score = glyphs ? total / glyphs : 0;
    for (i = 0; card->road[i] == '-' || card->road[i] == ' ' || card->road[i] == '.'; i++)
        ;                                          /* a shield's rim read as a dash */
    memmove(card->road, card->road + i, strlen(card->road + i) + 1);
}

/* ---- the arrow ---------------------------------------------------------------------------------------------- */

#define ICON_MAX (256 * 256)
static int g_steps[ICON_MAX];      /* steps from the stem's entry, -1 not reached */

/* Steps through the icon's ink from its bottom rows (where the stem enters); the most steps. */
static int walk_from_stem(const struct box *b, int w, int h)
{
    int head = 0, tail = 0, x, y, most = 0, run = 0, from = 0, to = -1, band = h - 1 - h / 16;
    for (x = 0; x <= w; x++) {                     /* the stem is the widest run of ink at the bottom: a U-turn's */
        int ink = 0;                               /* tip reaches the bottom too, but narrow */
        for (y = band; y < h && x < w; y++)
            ink |= piece_at(b, b->x0 + x, b->y0 + y);
        if (ink) {
            run++;
            continue;
        }
        if (run > to - from + 1)
            from = x - run, to = x - 1;
        run = 0;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int at = y * w + x;
            g_steps[at] = -1;
            if (y >= band && x >= from && x <= to && piece_at(b, b->x0 + x, b->y0 + y))
                g_steps[at] = 0, g_stack[tail++] = at;
        }
    while (head < tail) {
        int at = g_stack[head++], px = at % w, py = at / w, k;
        static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
        for (k = 0; k < 4; k++) {
            int nx = px + dx[k], ny = py + dy[k];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h || g_steps[ny * w + nx] >= 0
                    || !piece_at(b, b->x0 + nx, b->y0 + ny))
                continue;
            g_steps[ny * w + nx] = g_steps[at] + 1;
            if (g_steps[at] + 1 > most)
                most = g_steps[at] + 1;
            g_stack[tail++] = ny * w + nx;
        }
    }
    return most;
}

/* The middle (twice, to keep halves) of the icon's ink `from`..`to` steps from the stem. */
static int middle_of(int w, int h, int from, int to, int *x2, int *y2)
{
    long sx = 0, sy = 0, n = 0;
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            if (g_steps[y * w + x] >= from && g_steps[y * w + x] <= to)
                sx += x, sy += y, n++;
    if (!n)
        return 0;
    *x2 = (int)(2 * sx / n), *y2 = (int)(2 * sy / n);
    return 1;
}

/* Where the icon points: from a point a third of the icon back along the ink to its tip. */
static int classify_arrow(const struct box *b, int *arrow)
{
    int w = b->x1 - b->x0 + 1, h = b->y1 - b->y0 + 1, most, back = h * 35 / 100, tx, ty, bx, by, ax, ay, side;
    if (w * h > ICON_MAX || h < 12)
        return 0;
    most = walk_from_stem(b, w, h);
    if (most < h / 2 || !middle_of(w, h, most - 1, most, &tx, &ty)
            || !middle_of(w, h, most - back - 1, most - back + 1, &bx, &by))
        return 0;
    ax = tx - bx, ay = by - ty;                    /* up is positive */
    side = ax < 0 ? -ax : ax;
    if (ay > 0 && side * 1000 < ay * 414)
        *arrow = PN_STRAIGHT;
    else if (ay > 0 && side * 1000 < ay * 2414)
        *arrow = ax > 0 ? PN_SLIGHT_RIGHT : PN_SLIGHT_LEFT;
    else if (ay >= -side)
        *arrow = ax > 0 ? PN_RIGHT : PN_LEFT;
    else
        *arrow = PN_UTURN;
    return 1;
}

/* ---- one frame ---------------------------------------------------------------------------------------------- */

/* A roundabout icon at the card's left: arcs of a ring (Waze draws it in two shades, so it falls apart) around one
 * digit, the exit. Its box goes to `ring`; the exit, or 0. Right-hand traffic: exit 1 turns right, 2 goes on,
 * 3 turns left, more comes back. */
static int find_roundabout(const struct area *a, const struct pn_waze_card *card, struct box *ring)
{
    int left = card->x - a->x, top = card->y - a->y, i, digit = -1, w, h;
    struct box u = { 1 << 30, 1 << 30, -1, -1, 0, 0 };
    struct glyph g;
    for (i = 0; i < g_box_count; i++) {
        const struct box *b = &g_boxes[i];
        if (b->x1 - left > card->width * 28 / 100 || b->y1 - top > scale_y(a->frame, 110) || b->area < 20)
            continue;
        if (b->x0 < u.x0) u.x0 = b->x0;
        if (b->y0 < u.y0) u.y0 = b->y0;
        if (b->x1 > u.x1) u.x1 = b->x1;
        if (b->y1 > u.y1) u.y1 = b->y1;
    }
    w = u.x1 - u.x0 + 1, h = u.y1 - u.y0 + 1;
    if (u.x1 < 0 || h < scale_y(a->frame, 40) || w * 100 < h * 80 || w * 100 > h * 125)
        return 0;
    for (i = 0; i < g_box_count; i++) {            /* the digit: alone in the middle, a third of the ring high */
        const struct box *b = &g_boxes[i];
        int bh = b->y1 - b->y0 + 1;
        if (b->x0 <= u.x0 + w / 5 || b->x1 >= u.x1 - w / 5 || b->y0 <= u.y0 + h / 5 || b->y1 >= u.y1 - h / 5)
            continue;
        if (bh * 100 < h * 22 || bh * 100 > h * 55 || digit >= 0)
            return 0;
        digit = i;
    }
    if (digit < 0)
        return 0;
    g.box = g_boxes[digit];
    match(&g, pn_number_glyphs, 10, 0, 0);
    if (g.score[0] / 10 < NUMBER_GATE || pn_number_glyphs[g.best[0]].text[0] == '0')
        return 0;
    *ring = u;
    return pn_number_glyphs[g.best[0]].text[0] - '0';
}

/* The "back to route" pill ("Перейти до маршруту", "Go to route"): a low card holding one line of text and no
 * icon, the line in the middle, wider than a third of the card. */
static int is_pill(const struct area *a, const struct pn_waze_card *card)
{
    struct glyph line[MAX_GLYPHS];
    int left = card->x - a->x, right = left + card->width - 1, top = card->y - a->y;
    int n, i, x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1, margin_left, margin_right;
    if (card->height > scale_y(a->frame, 130))
        return 0;
    n = glyphs_in(left, right, top, top + card->height - 1, line);
    if (n < 8)
        return 0;
    for (i = 0; i < n; i++) {
        const struct box *b = &line[i].box;
        if (b->x0 < x0) x0 = b->x0;
        if (b->x1 > x1) x1 = b->x1;
        if (b->y0 < y0) y0 = b->y0;
        if (b->y1 > y1) y1 = b->y1;
        if (b->y1 - b->y0 + 1 > scale_y(a->frame, 34))
            return 0;                              /* an icon or a big distance: a maneuver card */
    }
    margin_left = x0 - left, margin_right = right - x1;
    return (x1 - x0) * 3 > card->width && y1 - y0 < scale_y(a->frame, 40)
           && (margin_left > margin_right ? margin_left - margin_right : margin_right - margin_left) * 100 < card->width * 15;
}

/* The last row (area rows) of the street: above the thin grey line that opens the "then" strip, if there is one. */
static int above_strip(const struct area *a, const struct pn_waze_card *card, int from, int bottom)
{
    int y, x, inset = card->width / 10;
    for (y = from; y <= bottom; y++) {
        int hits = 0, total = 0;
        for (x = card->x + inset; x < card->x + card->width - inset; x += 2, total++) {
            int spread, luma = luma_at(a->frame, x, a->y + y, &spread);
            hits += spread < GREY && (a->light_ink ? luma - a->bg : a->bg - luma) >= 12
                    && (a->light_ink ? luma - a->bg : a->bg - luma) <= 110;
        }
        if (total && hits * 100 >= total * 80)
            return y - 2;
    }
    return bottom;
}

static int read_card(const struct area *a, struct pn_waze_card *card)
{
    struct glyph line[MAX_GLYPHS];
    const struct box *icon = 0;
    int left = card->x - a->x, right = left + card->width - 1, bottom = card->y - a->y + card->height - 1;
    int i, n, below;
    make_ink(a, card);
    find_pieces(a, card);
    for (i = 0; i < g_box_count; i++) {           /* the icon: the tallest piece at the left, taller than text; */
        const struct box *b = &g_boxes[i];        /* not against the card's height, which grows with a second */
        if (b->x0 - left < card->width * 30 / 100 && b->y1 - b->y0 + 1 >= scale_y(a->frame, 30)
                && (!icon || b->y1 - b->y0 > icon->y1 - icon->y0))   /* street line and the "then" strip */
            icon = b;
    }
#ifdef PN_WAZE_DEBUG
    fprintf(stderr, "card %d,%d %dx%d bg %d light %d\n", card->x, card->y, card->width, card->height, a->bg,
            a->light_ink);
    for (i = 0; i < g_box_count; i++)
        fprintf(stderr, "  piece %d,%d-%d,%d area %d%s\n", g_boxes[i].x0 - left, g_boxes[i].y0 - (card->y - a->y),
                g_boxes[i].x1 - left, g_boxes[i].y1 - (card->y - a->y), g_boxes[i].area,
                &g_boxes[i] == icon ? " icon" : "");
#endif
    {                                              /* a ring with the exit number falls apart: it goes first */
        static const int by_exit[] = { PN_RIGHT, PN_STRAIGHT, PN_LEFT };
        static struct box ring;
        card->exit = find_roundabout(a, card, &ring);
        if (card->exit) {
            card->arrow = card->exit <= 3 ? by_exit[card->exit - 1] : PN_UTURN;
            icon = &ring;
        }
    }
    if (!icon) {
        card->off_route = is_pill(a, card);
        return card->off_route;
    }
    n = glyphs_in(icon->x1 + 1, right, icon->y0, icon->y1, line);
    if (!n || !read_distance(line, n, card) || (!card->exit && !classify_arrow(icon, &card->arrow)))
        return 0;
    below = icon->y1;
    for (i = 0; i < n; i++)
        if (line[i].box.y1 > below)
            below = line[i].box.y1;
    bottom = above_strip(a, card, below + 2, bottom);
    read_street(a, left, right, below + 2, bottom, card);
    return 1;
}

int pn_waze_read(const struct pn_frame *frame, struct pn_waze_card *card)
{
    static const int nominal[][5] = { { 0, 122, 12, 487, 167 }, { 0, 8, 10, 440, 140 },
                                      { 1, 880, 19, 542, 144 }, { 1, 880, 55, 542, 144 },
                                      { 1, 880, 5, 542, 144 },
                                      { 0, 122, 92, 487, 167 },     /* under the map buttons after a tap */
                                      { 0, 122, 92, 487, 100 } };   /* and a low one there (the pill) */
    struct area a;
    unsigned i;
    memset(card, 0, sizeof *card);
    if (!frame->data || frame->width < 320 || frame->height < 180)
        return 0;
    for (i = 0; i < 2 * sizeof nominal / sizeof nominal[0]; i++) {   /* each with the dock, then without */
        const int *n = nominal[i / 2];
        if (i % 2 && n[0] != 0)
            continue;
        if (find_card(frame, n[0], n[1], n[2], n[3], n[4], i % 2 == 0, &a, card) && read_card(&a, card)) {
            card->found = 1;
            card->layout = n[0];
            return 1;
        }
        memset(card, 0, sizeof *card);
    }
    return 0;
}

/* ---- the alert card (speed camera) -------------------------------------------------------------------------- */

static void rgb_at(const struct pn_frame *f, int x, int y, int *r, int *g, int *b)
{
    const unsigned char *p = f->data + (long)y * f->stride + (long)x * (f->pixels == PN_PIXELS_RGB ? 3 : 4);
    *r = f->pixels == PN_PIXELS_RGB ? p[0] : p[2];
    *g = p[1];
    *b = f->pixels == PN_PIXELS_RGB ? p[2] : p[0];
}

static int alert_scale(const struct pn_frame *f, int v) { return (v * f->height + REF_H / 2) / REF_H; }

static int is_button_blue(const struct pn_frame *f, int x, int y)
{
    int r, g, b;
    rgb_at(f, x, y, &r, &g, &b);
    return b >= 200 && r >= 25 && r <= 125 && g >= 115 && g <= 195;
}

/* The close button: the lowest band of rows (bottom 45 % of the frame, left 60 %) with a wide blue run; 1 and its
 * box. White letters inside break a row's blue, so a row counts by its share of blue, and the edges come from the
 * rows' outermost blue. */
static int find_button(const struct pn_frame *f, int *left, int *top, int *right, int *bottom)
{
    int step = alert_scale(f, 2) < 1 ? 1 : alert_scale(f, 2), x_end = f->width * 60 / 100, y, x;
    int need = alert_scale(f, 200), y_low = -1, y_high = -1, gap = 0;
    for (y = f->height - 1; y >= f->height * 55 / 100; y -= step) {
        int count = 0;
        for (x = 0; x < x_end; x += step)
            count += is_button_blue(f, x, y);
        if (count * step >= need) {
            if (y_low < 0)
                y_low = y;
            y_high = y, gap = 0;
        } else if (y_low >= 0 && (gap += step) > alert_scale(f, 4))
            break;
    }
    if (y_low < 0 || y_low - y_high < alert_scale(f, 40) || y_low - y_high > alert_scale(f, 95))
        return 0;
    *left = x_end, *right = -1;
    for (y = y_high + (y_low - y_high) / 4; y <= y_low - (y_low - y_high) / 4; y += step)
        for (x = 0; x < x_end; x++)
            if (is_button_blue(f, x, y)) {
                if (x < *left) *left = x;
                if (x > *right) *right = x;
            }
    *top = y_high, *bottom = y_low;
    return *right - *left >= alert_scale(f, 250) && *right - *left <= alert_scale(f, 520);
}

/* The camera icon at the card's top right: white and light blue, a saturated blue lens, a black dial. */
static int is_camera_icon(const struct pn_frame *f, int x0, int y0, int x1, int y1)
{
    int x, y, total = 0, light = 0, blue = 0, black = 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++, total++) {
            int r, g, b, luma;
            rgb_at(f, x, y, &r, &g, &b);
            luma = (r * 299 + g * 587 + b * 114) / 1000;
            light += luma >= 185;
            blue += b >= 160 && b - r >= 90;
            black += luma < 35;
        }
#ifdef PN_WAZE_DEBUG
    fprintf(stderr, "icon light %d blue %d black %d of %d\n", light, blue, black, total);
#endif
    return total && light * 100 >= total * 8 && blue * 100 >= total && black * 100 >= total * 2;
}

int pn_waze_alert_read(const struct pn_frame *frame, struct pn_waze_alert *alert)
{
    struct area a;
    struct pn_waze_card card;
    struct glyph line[MAX_GLYPHS];
    int left, top, right, bottom, share, i, k, n, base = -1, tall = 0, icon_x, words[MAX_GLYPHS], word_count = 0;
    int cap = 0;
    memset(alert, 0, sizeof *alert);
    if (!frame->data || frame->width < 320 || frame->height < 180 || !find_button(frame, &left, &top, &right, &bottom))
        return 0;
    memset(&card, 0, sizeof card);
    card.x = left;
    card.y = top - alert_scale(frame, 95);
    if (card.y < 0)
        card.y = 0;
    card.width = right - left + 1;
    card.height = top - alert_scale(frame, 3) - card.y;
    if (card.width > MAX_W || card.height > MAX_H || card.height < alert_scale(frame, 50))
        return 0;
    a.frame = frame;
    a.x = card.x, a.y = card.y, a.w = card.width, a.h = card.height;
    a.bg = background(frame, card.x + card.width / 20, card.y + card.height / 6, card.x + card.width * 6 / 10,
                      card.y + card.height - 2, 18, &share);
    if (a.bg > 110 || share < 45)
        return 0;
    a.light_ink = 1;
    icon_x = right - alert_scale(frame, 80);
    if (!is_camera_icon(frame, icon_x, top - alert_scale(frame, 85), right - alert_scale(frame, 4),
                        top - alert_scale(frame, 25)))
        return 0;
    make_ink(&a, &card);
    find_pieces(&a, &card);
    for (i = 0; i < g_box_count; i++) {           /* the distance: the lowest text line left of the icon */
        const struct box *b = &g_boxes[i];
        int h = b->y1 - b->y0 + 1;
        if (h >= alert_scale(frame, 8) && h <= alert_scale(frame, 40) && a.x + b->x1 < icon_x && b->y1 > base)
            base = b->y1;
    }
    if (base < 0)
        return 0;
    for (i = 0; i < g_box_count; i++) {
        const struct box *b = &g_boxes[i];
        int h = b->y1 - b->y0 + 1;
        if (h <= alert_scale(frame, 40) && a.x + b->x1 < icon_x && b->y1 >= base - alert_scale(frame, 4) && h > tall)
            tall = h;
    }
    n = glyphs_in(0, icon_x - a.x, base - tall * 13 / 10, base + tall / 3, line);   /* a comma hangs below */
    for (i = 0; i < n; i++)
        if (line[i].box.y1 - line[i].box.y0 + 1 > cap)
            cap = line[i].box.y1 - line[i].box.y0 + 1;
#ifdef PN_WAZE_DEBUG
    for (i = 0; i < n; i++)
        fprintf(stderr, "  glyph %d,%d-%d,%d\n", line[i].box.x0, line[i].box.y0, line[i].box.x1, line[i].box.y1);
#endif
    for (i = 0; i < n; i++)                        /* words: "За" "350" "м" */
        if (!i || line[i].box.x0 - line[i - 1].box.x1 > cap * 2 / 5)
            words[word_count++] = i;
    for (k = 1; k <= word_count; k++) {           /* "За 350 м", "In 1,2 km": the number from the second
                                                      word on (a Cyrillic З reads as a 3), the first one last */
        i = k % word_count;
        memset(&card, 0, sizeof card);
        if (read_distance(&line[words[i]], n - words[i], &card)) {
            snprintf(alert->distance, sizeof alert->distance, "%s", card.distance);
            alert->unit = card.unit;
            alert->distance_score = card.distance_score;
            alert->found = 1;
            alert->x = a.x, alert->y = a.y, alert->width = a.w, alert->height = a.h;
            return 1;
        }
    }
    return 0;
}

long pn_waze_metres(const char *distance, const char *unit)
{
    long whole = 0, tenths = 0;
    int digits = 0;
    if (!distance || !unit)
        return -1;
    for (; *distance >= '0' && *distance <= '9'; distance++, digits++)
        whole = whole * 10 + (*distance - '0');
    if ((*distance == '.' || *distance == ',') && distance[1] >= '0' && distance[1] <= '9')
        tenths = distance[1] - '0';
    if (!digits || whole > 100000)
        return -1;
    if (!strcmp(unit, "km"))
        return whole * 1000 + tenths * 100;
    if (!strcmp(unit, "mi"))
        return (whole * 10 + tenths) * 1609 / 10;
    if (!strcmp(unit, "ft"))
        return whole * 3048 / 10000;
    if (!strcmp(unit, "yd"))
        return whole * 9144 / 10000;
    return whole;
}

int pn_waze_camera(struct pn_waze_alert_hold *hold, const struct pn_waze_alert *alert, long now_ms,
                   const struct pn_hint *turn, struct pn_hint *out)
{
    long turn_m;
    if (alert && alert->found) {
        hold->active = 1;
        snprintf(hold->distance, sizeof hold->distance, "%s", alert->distance);
        hold->unit = alert->unit;
        hold->last_seen_ms = now_ms;
    } else if (hold->active && now_ms - hold->last_seen_ms > PN_WAZE_ALERT_HOLD)
        hold->active = 0;
    if (!hold->active)
        return 0;
    turn_m = turn ? pn_waze_metres(turn->distance, turn->unit) : -1;
    if (turn && (turn_m < 0 || turn_m <= PN_WAZE_CAMERA_FIRST_M))
        return 0;
    memset(out, 0, sizeof *out);
    out->camera = 1;
    snprintf(out->distance, sizeof out->distance, "%s", hold->distance);
    out->unit = hold->unit ? hold->unit : "m";
    return 1;
}

/* ---- many frames -------------------------------------------------------------------------------------------- */

void pn_waze_tracker_init(struct pn_waze_tracker *tracker)
{
    memset(tracker, 0, sizeof *tracker);
    tracker->candidate_arrow = -1;
}

/* The same maneuver again: the distance at once, a new street after two frames in a row. */
static void follow(struct pn_waze_tracker *t, const struct pn_waze_card *card)
{
    snprintf(t->hint.distance, sizeof t->hint.distance, "%s", card->distance);
    t->hint.unit = card->unit;
    if (!card->road[0] || !strcmp(card->road, t->hint.road)) {
        t->candidate_road_count = 0;
        return;
    }
    if (!t->hint.road[0] || (!strcmp(card->road, t->candidate_road) && ++t->candidate_road_count >= 2)) {
        snprintf(t->hint.road, sizeof t->hint.road, "%s", card->road);
        t->candidate_road_count = 0;
        return;
    }
    if (strcmp(card->road, t->candidate_road)) {
        snprintf(t->candidate_road, sizeof t->candidate_road, "%s", card->road);
        t->candidate_road_count = 1;
    }
}

int pn_waze_track(struct pn_waze_tracker *t, const struct pn_waze_card *card, long now_ms, struct pn_hint *hint)
{
    if (!card->found) {
        t->candidate_count = t->off_route_count = 0;
        if (now_ms - t->last_seen_ms >= PN_WAZE_HOLD_MS)
            t->active = t->off_route = 0;
    } else if (card->off_route) {               /* the old maneuver is void: Waze asks to get back to the route */
        t->last_seen_ms = now_ms;
        t->candidate_count = 0;
        if (++t->off_route_count >= PN_WAZE_CONFIRM)
            t->off_route = 1, t->active = 0;
    } else {
        t->off_route_count = 0;
        t->off_route = 0;
        t->last_seen_ms = now_ms;
        int key = card->arrow + 16 * card->exit;   /* the maneuver: arrow and roundabout exit */
        if (t->active && card->arrow == t->hint.arrow && card->exit == t->hint.exit) {
            t->candidate_count = 0;
            follow(t, card);
        } else {
            t->candidate_count = key == t->candidate_arrow ? t->candidate_count + 1 : 1;
            t->candidate_arrow = key;
            if (t->candidate_count >= PN_WAZE_CONFIRM) {
                t->active = 1;
                t->hint.arrow = card->arrow;
                t->hint.exit = card->exit;
                t->hint.exit_angle = pn_arrow_angle(card->arrow);
                t->hint.road[0] = 0;
                t->candidate_road_count = 0;
                follow(t, card);
            }
        }
    }
    if (t->active)
        *hint = t->hint;
    return t->active;
}
