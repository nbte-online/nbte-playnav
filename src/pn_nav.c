/* pn_nav.c - see pn_nav.h. */
#include "pn_nav.h"
#include "pn_arrows.h"

#define SET_VISIBILITY    0x204
#define SWITCH_VISIBILITY 0x20E
#define TEXTAREA_SET_TEXT 0x210
#define LINE_WIDTH        0x219
#define FILL_COLOR        0x21B
#define IMAGE_ADD_POLYGON 0x21D
#define REMOVE_ALL_ITEMS  0x220

#define WHITE      4               /* FillColor palette index */
#define GREY       3
#define OUTLINE    2               /* ImageAddPolygon style */
#define LANE_STRIP      0x24       /* 6WB lane strip, drawn into; 0x23 is its hidden twin */
#define LANE_STRIP_TWIN 0x23
#define LANE_PITCH      18         /* px from one lane arrow to the next */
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

/* ISO-8859-15 byte of a character, or '?' */
static unsigned char latin9(unsigned long c)
{
    static const unsigned short swapped[8][2] = { {0xA4, 0x20AC}, {0xA6, 0x160}, {0xA8, 0x161}, {0xB4, 0x17D},
                                                  {0xB8, 0x17E}, {0xBC, 0x152}, {0xBD, 0x153}, {0xBE, 0x178} };
    int i;
    for (i = 0; i < 8; i++) {
        if (c == swapped[i][1])
            return (unsigned char)swapped[i][0];
        if (c == swapped[i][0])
            return '?';
    }
    return c < 0x100 ? (unsigned char)c : '?';
}

/* Decimal point, never comma: the 6WB distance font has no comma and the 6WA blanks the whole text. The phone's
 * UTF-8 goes out as ISO-8859-15 (6WB, '?' where it has no letter) or UTF-16BE (6WA), at most `limit` characters;
 * control characters become '?'. */
static void add_text(struct builder *b, unsigned handle, const char *value, int limit)
{
    unsigned char data[3 + 4 * TEXT_LIMIT + 2], *at = data;
    const unsigned char *in = (const unsigned char *)value;
    int i;
    put16(&at, handle);
    *at++ = b->profile->utf16 ? 0 : 1;
    for (i = 0; *in && i < limit; i++) {
        unsigned long c = next_character(&in);
        if (c == ',')
            c = '.';
        else if (c < 0x20 || c == 0x7F)
            c = '?';
        if (!b->profile->utf16) {
            *at++ = latin9(c);
        } else if (c >= 0x10000) {
            put16(&at, (unsigned)(0xD800 + ((c - 0x10000) >> 10)));
            put16(&at, (unsigned)(0xDC00 + ((c - 0x10000) & 0x3FF)));
        } else {
            put16(&at, (unsigned)c);
        }
    }
    *at++ = 0;
    if (b->profile->utf16)
        *at++ = 0;
    add(b, TEXTAREA_SET_TEXT, data, (int)(at - data));
}

static void add_show(struct builder *b, const struct pn_hint *hint, int text_only)
{
    const struct pn_profile *p = b->profile;
    const struct pn_arrow *arrow = &p->arrows[hint->arrow];
    unsigned char data[6 + 4 * PN_ARROW_POINTS], *at;
    int i;
    if (text_only) {
        add_text(b, p->distance, hint->distance, TEXT_LIMIT);
        add_text(b, p->unit, hint->unit, UNIT_LIMIT);
        return;
    }
    at = data; put16(&at, p->plane);
    add(b, REMOVE_ALL_ITEMS, data, 2);
    at = data; put16(&at, p->plane); *at++ = 0;
    add(b, LINE_WIDTH, data, 3);
    at = data; put16(&at, p->plane); *at++ = WHITE;
    add(b, FILL_COLOR, data, 3);
    at = data; put16(&at, p->plane); put16(&at, 0); *at++ = FILLED; *at++ = arrow->count;
    for (i = 0; i < arrow->count; i++) {
        put16(&at, (unsigned)arrow->points[i][0] & 0xFFFF);
        put16(&at, (unsigned)arrow->points[i][1] & 0xFFFF);
    }
    add(b, IMAGE_ADD_POLYGON, data, (int)(at - data));
    at = data; put16(&at, p->twin); put16(&at, p->plane);
    add(b, SWITCH_VISIBILITY, data, 4);
    add_visibility(b, p->plane, 1);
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
    }
    return b.count;
}

/* A small up arrow for one lane at slot x; tilt -1 left, 1 right. */
static int lane_arrow(unsigned char *at, int x, int tilt)
{
    static const short shape[7][2] = { {6, 0}, {12, 8}, {8, 8}, {8, 22}, {4, 22}, {4, 8}, {0, 8} };
    unsigned char *start = at;
    int i;
    for (i = 0; i < 7; i++) {
        int px = x + shape[i][0] + (shape[i][1] < 22 ? tilt * (22 - shape[i][1]) / 4 : 0);
        put16(&at, (unsigned)px & 0xFFFF);
        put16(&at, (unsigned)shape[i][1]);
    }
    return (int)(at - start);
}

int pn_lane_args(const char *target_name, const struct pn_lane_set *lanes, char out[][PN_ARG_BYTES])
{
    const struct pn_target *target = find_target(target_name);
    struct builder b = { 0, out, 0 };
    unsigned char data[8 + 4 * 7], *at;
    int i, k;
    if (!target)
        return -1;
    for (i = 0; target->profiles[i] >= 0; i++)
        if (!strcmp(pn_profiles[target->profiles[i]].name, "6wb"))
            b.profile = &pn_profiles[target->profiles[i]];
    if (!b.profile)
        return 0;
    if (!lanes || !lanes->count) {
        add_visibility(&b, LANE_STRIP, 0);
        return b.count;
    }
    at = data; put16(&at, LANE_STRIP);
    add(&b, REMOVE_ALL_ITEMS, data, 2);
    at = data; put16(&at, LANE_STRIP); *at++ = 1;
    add(&b, LINE_WIDTH, data, 3);
    for (k = 0; k < lanes->count && k < PN_LANES; k++) {
        const struct pn_lane *lane = &lanes->lanes[k];
        int direction = lane->has_highlight ? lane->highlight : lane->angle_count ? lane->angles[0] : 0;
        int tilt = direction >= LANE_TILT_FROM ? 1 : direction <= -LANE_TILT_FROM ? -1 : 0;
        at = data; put16(&at, LANE_STRIP); *at++ = lane->status == PN_LANE_NOT_GOOD ? GREY : WHITE;
        add(&b, FILL_COLOR, data, 3);
        at = data; put16(&at, LANE_STRIP); put16(&at, (unsigned)k);
        *at++ = lane->status == PN_LANE_GOOD ? OUTLINE : FILLED;
        *at++ = 7;
        at += lane_arrow(at, 4 + k * LANE_PITCH, tilt);
        add(&b, IMAGE_ADD_POLYGON, data, (int)(at - data));
    }
    at = data; put16(&at, LANE_STRIP_TWIN); put16(&at, LANE_STRIP);
    add(&b, SWITCH_VISIBILITY, data, 4);
    add_visibility(&b, LANE_STRIP, 1);
    add_visibility(&b, LANE_STRIP_TWIN, 0);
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
    if (view->hint)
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
    snprintf(out, capacity, "Hints on cluster: %s (%s)\n%s\n%s\n%s\n%s\nSent %lu, failed %lu%s\n%s\n",
             view->enabled ? "on" : "off", view->target, phone, now, road, media, view->sent, view->failed,
             view->shown ? ", shown" : "", view->last_result[0] ? view->last_result : " ");
}
