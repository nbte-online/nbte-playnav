/* pn_list.c - see pn_list.h. */
#include "pn_list.h"

#define LIST_ID 1
#define MAX_TEXT 25                /* UTF-16 units the cluster reads */
#define INFO 0xC01
#define CONTENT 0xC02
#define POSITION 0xC03
#define OP_STATUS 0xC
#define INSTANCE 1
#define ICON_MUSIC 1
#define VIEW_OFF 0
#define VIEW_TITLE 2
#define VIEW_LIST 4
#define NO_LEVEL 6                 /* level bars beside the list: above 5 none is lit */
#define REPLACEMENT 0xFFFD

struct bytes {
    unsigned char data[PN_LIST_ARG_BYTES / 2];
    int length;
};

static void put(struct bytes *b, unsigned value)
{
    if (b->length < (int)sizeof b->data)
        b->data[b->length++] = (unsigned char)value;
}

static void put16(struct bytes *b, unsigned value)
{
    put(b, value >> 8);
    put(b, value);
}

/* One code point off the front of UTF-8 text; *used gets the bytes it took. Damage gives U+FFFD and one byte. */
static unsigned long code_point(const unsigned char *s, int *used)
{
    static const unsigned long least[] = { 0, 0, 0x80, 0x800, 0x10000 };
    int size = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    unsigned long value;
    int i;
    *used = 1;
    if (size == 0)
        return REPLACEMENT;
    if (size == 1)
        return s[0];
    value = s[0] & (0xFFu >> (size + 1));
    for (i = 1; i < size; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return REPLACEMENT;
        value = value << 6 | (s[i] & 0x3F);
    }
    if (value < least[size] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
        return REPLACEMENT;
    *used = size;
    return value;
}

/* Text field: encoding byte 0 (UTF-16), the text, NUL. A character that needs two units is never cut in half. */
static void put_text(struct bytes *b, const char *text)
{
    const unsigned char *s = (const unsigned char *)text;
    int units = 0, used;
    put(b, 0);
    while (*s) {
        unsigned long value = code_point(s, &used);
        int needs = value > 0xFFFF ? 2 : 1;
        if (units + needs > MAX_TEXT)
            break;
        if (needs == 2) {
            value -= 0x10000;
            put16(b, 0xD800 | (unsigned)(value >> 10));
            put16(b, 0xDC00 | (unsigned)(value & 0x3FF));
        } else {
            put16(b, (unsigned)value);
        }
        units += needs;
        s += used;
    }
    put16(b, 0);
}

static void put_info(struct bytes *b, const char *title, const char *subtitle, int view, int level, int line)
{
    put(b, LIST_ID);
    put(b, ICON_MUSIC);
    put(b, 1);                                  /* flag */
    put16(b, (unsigned)level);
    put_text(b, title);
    put_text(b, subtitle);
    put(b, (unsigned)view);
    put(b, 1);                                  /* upper separator */
    put(b, (unsigned)line);                     /* lower line */
}

static void put_row(struct bytes *b, const char *text)
{
    put16(b, 0);                                /* row number */
    put(b, LIST_ID);
    put(b, 0);                                  /* kind: text */
    put(b, 1);                                  /* dimmed like the stock lists */
    put(b, 0);
    put_text(b, text);
    put(b, 0);                                  /* symbol */
}

static void put_position(struct bytes *b, int cursor_row)
{
    put(b, LIST_ID);
    put16(b, 0);
    put16(b, 0);
    put16(b, (unsigned)cursor_row);
}

static void argument(char *out, unsigned function, const struct bytes *b)
{
    int at = snprintf(out, PN_LIST_ARG_BYTES, "%x:%x:%x:", INSTANCE, function, OP_STATUS), i;
    for (i = 0; i < b->length && at + 3 <= PN_LIST_ARG_BYTES; i++)
        at += snprintf(out + at, 3, "%02x", b->data[i]);
}

void pn_place(const struct pn_track *track, char *out, size_t capacity)
{
    out[0] = 0;
    if (track->has_index && track->has_count && track->count && track->index < track->count)
        snprintf(out, capacity, "%lu/%lu", track->index + 1, track->count);
}

void pn_track_args(const struct pn_track *track, char out[PN_LIST_ARGS][PN_LIST_ARG_BYTES])
{
    struct bytes info = { { 0 }, 0 }, content = { { 0 }, 0 }, position = { { 0 }, 0 };
    char place[32] = "", subtitle[PN_TITLE_BYTES + 40];
    put(&content, LIST_ID);
    put16(&content, 0);
    if (!track) {
        put_info(&info, "", "", VIEW_OFF, 0, 4);
        put_row(&content, "");
        put_position(&position, 0);
    } else if (track->previous[0] || track->following[0]) {
        pn_place(track, place, sizeof place);
        put_info(&info, place, "", VIEW_LIST, NO_LEVEL, 4);
        if (track->previous[0])
            put_row(&content, track->previous);
        put_row(&content, track->title);
        if (track->following[0])
            put_row(&content, track->following);
        put_position(&position, track->previous[0] ? 2 : 1);
    } else {
        pn_place(track, place, sizeof place);
        snprintf(subtitle, sizeof subtitle, "%s%s%s", place, place[0] && track->artist[0] ? " " : "", track->artist);
        put_info(&info, track->title, subtitle, VIEW_TITLE, 0, 0);
        put_row(&content, "");
        put_position(&position, 0);
    }
    put16(&content, 0xFFFF);                    /* end of rows */
    argument(out[0], INFO, &info);
    argument(out[1], CONTENT, &content);
    argument(out[2], POSITION, &position);
}
