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

/* Decimal point, never comma: the 6WB distance font has no comma and the 6WA blanks the whole text. */
static void add_text(struct builder *b, unsigned handle, const char *value, int limit)
{
    unsigned char data[3 + 2 * TEXT_LIMIT + 2], *at = data;
    int i;
    put16(&at, handle);
    *at++ = b->profile->utf16 ? 0 : 1;
    for (i = 0; value[i] && i < limit; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c == ',')
            c = '.';
        else if (c < 0x20 || c > 0x7E)
            c = '?';
        if (b->profile->utf16)
            *at++ = 0;
        *at++ = c;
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
    char phone[64], now[64], road[160], media[200], place[32], title[PN_TITLE_BYTES];
    if (view->age_s < 0)
        snprintf(phone, sizeof phone, "Phone: no data yet");
    else if (!view->guidance_messages)
        snprintf(phone, sizeof phone, "Phone: connected, no route");
    else if (view->age_s < 5)
        snprintf(phone, sizeof phone, "Phone: route guidance");
    else
        snprintf(phone, sizeof phone, "Phone: no data for %ld s", view->age_s);
    if (view->hint)
        snprintf(now, sizeof now, "Next: %s, %s %s", pn_arrow_text(view->hint->arrow), view->hint->distance,
                 view->hint->unit);
    else
        snprintf(now, sizeof now, "Next: -");
    if (view->hint && view->hint->road[0])
        snprintf(road, sizeof road, "Onto: %.26s", view->hint->road);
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
