/* pn_iap2.c - see pn_iap2.h. */
#include "pn_iap2.h"

#define LINK_HEADER 9
#define SYN 0x80                   /* control byte: link (re)synchronisation */

#define ROUTE_GUIDANCE_UPDATE 0x5201
#define MANEUVER_UPDATE       0x5202
#define LANE_GUIDANCE         0x5204
#define NOW_PLAYING_UPDATE    0x5001

/* RouteGuidanceUpdate parameters */
#define ROUTE_STATE               1
#define CURRENT_ROAD_NAME         3
#define LANE_GUIDANCE_INDEX       16
#define LANE_GUIDANCE_SHOWING     18
#define DISTANCE_TO_MANEUVER_TEXT 11
#define DISTANCE_TO_MANEUVER_UNIT 12
#define MANEUVER_LIST             13
#define SOURCE_NAME               19
#define SOURCE_SUPPORTS_GUIDANCE  20
/* ManeuverUpdate parameters */
#define MANEUVER_INDEX 1
#define MANEUVER_DESCRIPTION 2
#define MANEUVER_TYPE  3
#define ROAD_AFTER     4
#define BETWEEN_TEXT   6           /* distance from the maneuver before, display string */
#define BETWEEN_UNIT   7
#define DRIVING_SIDE   8
#define EXIT_ANGLE     11
/* LaneGuidanceInformation parameters; a LaneInformation is a parameter list of its own */
#define LANE_SET_INDEX   1
#define LANE_INFORMATION 2
#define LANE_POSITION    0
#define LANE_STATUS      1
#define LANE_ANGLES      2
#define LANE_HIGHLIGHT   3
#define NO_HIGHLIGHT     1000

/* NowPlayingUpdate: two groups, each a parameter list of its own */
#define MEDIA_ITEM 0
#define PLAYBACK   1
#define ITEM_TITLE  1
#define ITEM_ARTIST 12
#define PLAYBACK_STATUS      0
#define PLAYBACK_QUEUE_INDEX 2
#define PLAYBACK_QUEUE_COUNT 3
#define STOPPED 0

#define SLIGHT_FROM 20             /* degrees off straight ahead */
#define TURN_FROM   65
#define SHARP_FROM 115
#define UTURN_FROM  165

static const char *const g_units[] = { "km", "mi", "m", "yd", "ft" };
#define UNIT_COUNT ((int)(sizeof g_units / sizeof g_units[0]))

static unsigned u16(const unsigned char *at) { return (unsigned)at[0] << 8 | at[1]; }

static unsigned byte_sum(const unsigned char *data, int length)
{
    unsigned sum = 0;
    while (length-- > 0)
        sum += *data++;
    return sum & 0xFF;
}

static unsigned long number(const unsigned char *data, int length)
{
    unsigned long value = 0;
    while (length-- > 0)
        value = value << 8 | *data++;
    return value;
}

static int angle(const unsigned char *data, int length)
{
    long value = length > 0 && (data[0] & 0x80) ? -1 : 0;
    while (length-- > 0)
        value = (long)((unsigned long)value << 8 | *data++);
    return (int)value;
}

static void text(char *out, int capacity, const unsigned char *data, int length)
{
    int n = 0;
    while (n < length && n < capacity - 1 && data[n])
        n++;
    memcpy(out, data, (size_t)n);
    out[n] = 0;
}

int pn_arrow_of(int type, int has_angle, int exit_angle, int left_traffic)
{
    int turn = !has_angle ? 0 : exit_angle < 0 ? -exit_angle : exit_angle, right = exit_angle > 0;
    switch (type) {
    case 1: return PN_LEFT;
    case 2: return PN_RIGHT;
    case 3: case 51: return PN_STRAIGHT;
    case 4: case 18: case 19: case 26: return left_traffic ? PN_UTURN_RIGHT : PN_UTURN;
    case 8:                         /* an off-ramp leaves on the side cars drive on, unless the angle says */
        return (turn ? right : !left_traffic) ? PN_EXIT_RIGHT : PN_EXIT_LEFT;
    case 10: case 12: case 27: return PN_ARRIVE;
    case 13: case 52: return PN_KEEP_LEFT;
    case 14: case 53: return PN_KEEP_RIGHT;
    case 20: return PN_END_LEFT;
    case 21: return PN_END_RIGHT;
    case 22: return PN_EXIT_LEFT;
    case 23: return PN_EXIT_RIGHT;
    case 24: return PN_ARRIVE_LEFT;
    case 25: return PN_ARRIVE_RIGHT;
    case 47: return PN_SHARP_LEFT;
    case 48: return PN_SHARP_RIGHT;
    case 49: return PN_SLIGHT_LEFT;
    case 50: return PN_SLIGHT_RIGHT;
    }
    if (turn < SLIGHT_FROM)
        return type == 9 ? PN_MERGE : PN_STRAIGHT;            /* an on-ramp that goes on ahead joins the highway */
    if (turn >= UTURN_FROM)
        return left_traffic ? PN_UTURN_RIGHT : PN_UTURN;
    if (turn >= SHARP_FROM)
        return right ? PN_SHARP_RIGHT : PN_SHARP_LEFT;
    if (turn >= TURN_FROM)
        return right ? PN_RIGHT : PN_LEFT;
    return right ? PN_SLIGHT_RIGHT : PN_SLIGHT_LEFT;
}

int pn_arrow_known(int type)
{
    return (type >= 1 && type <= 4) || type == 10 || (type >= 12 && type <= 14) || (type >= 18 && type <= 27)
           || (type >= 47 && type <= 53) || pn_exit_of(type) > 0;
}

const char *pn_maneuver_name(int type)
{
    static const char *const names[] = {      /* iAP2 ManeuverType 0..27; second-hand, not yet
                                                  * confirmed on a recorded session (the record shows the number) */
        "no turn", "left", "right", "straight", "U-turn", "follow road", "enter roundabout", "exit roundabout",
        "off ramp", "on ramp", "arrive end of navigation", "start route", "arrive at destination", "keep left",
        "keep right", "enter ferry", "exit ferry", "change ferry", "start route with U-turn", "U-turn at roundabout",
        "left at end", "right at end", "highway off ramp left", "highway off ramp right", "arrive left",
        "arrive right", "U-turn when possible", "arrive end of directions" };
    if (type >= 0 && type < (int)(sizeof names / sizeof names[0]))
        return names[type];
    if (pn_exit_of(type))
        return "roundabout exit";
    switch (type) {
    case 47: return "sharp left";
    case 48: return "sharp right";
    case 49: return "slight left";
    case 50: return "slight right";
    case 51: return "change highway";
    case 52: return "change highway left";
    case 53: return "change highway right";
    }
    return "?";
}

int pn_exit_of(int type)
{
    return type >= 28 && type <= 46 ? type - 27 : 0;
}

static void forget_route(struct pn_session *session)
{
    session->have_list = 0;
    session->unit = -1;
    session->distance[0] = 0;
    session->current_road[0] = 0;
    memset(session->maneuvers, 0, sizeof session->maneuvers);
    session->next_slot = 0;
    session->route_seen = 0;
    session->route_state = -1;
    session->has_lane_index = 0;
    session->lane_showing = 1;
    memset(session->lane_sets, 0, sizeof session->lane_sets);
    session->next_lane_set = 0;
    session->has_held = 0;
    session->source_name[0] = 0;
    session->source_guides = -1;
}

static void forget_playing(struct pn_session *session)
{
    session->title[0] = session->artist[0] = 0;
    session->status = -1;
    session->has_index = session->has_count = 0;
    memset(session->titles, 0, sizeof session->titles);
    session->next_title = 0;
}

void pn_session_init(struct pn_session *session)
{
    memset(session, 0, sizeof *session);
    session->unit = -1;
    session->status = -1;
    session->route_state = -1;
    session->lane_showing = 1;
    session->source_guides = -1;
}

static struct pn_maneuver *maneuver_slot(struct pn_session *session, unsigned index)
{
    struct pn_maneuver *slot;
    int i;
    for (i = 0; i < PN_MANEUVERS; i++)
        if (session->maneuvers[i].used && session->maneuvers[i].index == index)
            return &session->maneuvers[i];
    slot = &session->maneuvers[session->next_slot];
    session->next_slot = (session->next_slot + 1) % PN_MANEUVERS;
    memset(slot, 0, sizeof *slot);
    slot->used = 1;
    slot->index = index;
    slot->between_unit = -1;
    return slot;
}

/* 1 when every parameter length stays inside the body. */
static int parameters_fit(const unsigned char *body, int length)
{
    int at = 0;
    while (at < length) {
        int size;
        if (at + 4 > length)
            return 0;
        size = (int)u16(body + at);
        if (size < 4 || at + size > length)
            return 0;
        at += size;
    }
    return 1;
}

/* The row the phone shows now, else 0. */
static const struct pn_lane_set *lanes_shown(const struct pn_session *session)
{
    int i;
    if (!session->has_lane_index || !session->lane_showing)
        return 0;
    for (i = 0; i < PN_LANE_SETS; i++)
        if (session->lane_sets[i].used && session->lane_sets[i].index == session->lane_index
                && session->lane_sets[i].count > 0)
            return &session->lane_sets[i];
    return 0;
}

/* After every route or lane message: the row shown now is kept for its maneuver; a new current maneuver (the turn
 * passed, or a reroute) or no maneuver list drops it. */
static void hold_lanes(struct pn_session *session)
{
    const struct pn_lane_set *shown = lanes_shown(session);
    if (shown && session->have_list) {
        session->held = *shown;
        session->held_for = session->current;
        session->has_held = 1;
    } else if (!session->have_list || session->held_for != session->current) {
        session->has_held = 0;
    }
}

static void apply_route_update(struct pn_session *session, const unsigned char *body, int length)
{
    int at;
    session->route_seen = 1;
    for (at = 0; at < length; at += (int)u16(body + at)) {
        const unsigned char *data = body + at + 4;
        int size = (int)u16(body + at) - 4;
        switch (u16(body + at + 2)) {
        case ROUTE_STATE:
            session->route_state = (int)number(data, size);
            break;
        case LANE_GUIDANCE_INDEX:
            session->has_lane_index = 1;
            session->lane_index = (unsigned)number(data, size);
            break;
        case LANE_GUIDANCE_SHOWING:
            session->lane_showing = number(data, size) != 0;
            break;
        case CURRENT_ROAD_NAME:
            text(session->current_road, sizeof session->current_road, data, size);
            break;
        case DISTANCE_TO_MANEUVER_TEXT:
            text(session->distance, sizeof session->distance, data, size);
            break;
        case DISTANCE_TO_MANEUVER_UNIT:
            session->unit = (int)number(data, size);
            break;
        case SOURCE_NAME:
            text(session->source_name, sizeof session->source_name, data, size);
            break;
        case SOURCE_SUPPORTS_GUIDANCE:
            session->source_guides = number(data, size) != 0;
            break;
        case MANEUVER_LIST:
            session->have_list = size >= 2;
            if (session->have_list)
                session->current = u16(data);
            session->has_next = size >= 4;
            if (session->has_next)
                session->next = u16(data + 2);
            break;
        }
    }
}

/* The parameters of an update in short: numbers of up to 4 bytes in hex, anything longer (a text) only by its size,
 * so no road name gets into the record. The index is left out: it says nothing about the maneuver. */
static void describe_parameters(char *out, size_t capacity, const unsigned char *body, int length)
{
    size_t used = 0;
    int at, step;
    out[0] = 0;
    for (at = 0; at + 4 <= length && used + 1 < capacity; at += step) {
        unsigned id = u16(body + at + 2);
        int size, n;
        step = (int)u16(body + at);
        if (step < 4 || at + step > length)
            break;
        size = step - 4;
        if (id == MANEUVER_INDEX)
            continue;
        n = size <= 4 ? snprintf(out + used, capacity - used, "%s%u=%lx", used ? " " : "", id,
                                 number(body + at + 4, size))
                      : snprintf(out + used, capacity - used, "%s%u:%db", used ? " " : "", id, size);
        if (n < 0 || (size_t)n >= capacity - used) {
            out[used] = 0;
            break;
        }
        used += (size_t)n;
    }
}

static void apply_maneuver_update(struct pn_session *session, const unsigned char *body, int length)
{
    struct pn_maneuver *maneuver = 0;
    int at;
    for (at = 0; at < length; at += (int)u16(body + at))
        if (u16(body + at + 2) == MANEUVER_INDEX)
            maneuver = maneuver_slot(session, (unsigned)number(body + at + 4, (int)u16(body + at) - 4));
    if (!maneuver)
        return;
    for (at = 0; at < length; at += (int)u16(body + at)) {
        const unsigned char *data = body + at + 4;
        int size = (int)u16(body + at) - 4;
        switch (u16(body + at + 2)) {
        case MANEUVER_TYPE:
            maneuver->has_type = 1;
            maneuver->type = (int)number(data, size);
            break;
        case DRIVING_SIDE:
            maneuver->left_traffic = angle(data, size) == 1;
            break;
        case EXIT_ANGLE:
            maneuver->has_angle = 1;
            maneuver->exit_angle = angle(data, size);
            break;
        case ROAD_AFTER:
            text(maneuver->road, sizeof maneuver->road, data, size);
            break;
        case MANEUVER_DESCRIPTION:
            text(maneuver->description, sizeof maneuver->description, data, size);
            break;
        case BETWEEN_TEXT:
            text(maneuver->between, sizeof maneuver->between, data, size);
            break;
        case BETWEEN_UNIT:
            maneuver->between_unit = (int)number(data, size);
            break;
        }
    }
    describe_parameters(maneuver->params, sizeof maneuver->params, body, length);
}

static const unsigned char *find_parameter(const unsigned char *body, int length, unsigned wanted, int *size);

static struct pn_lane_set *lane_set_slot(struct pn_session *session, unsigned index)
{
    struct pn_lane_set *slot;
    int i;
    for (i = 0; i < PN_LANE_SETS; i++)
        if (session->lane_sets[i].used && session->lane_sets[i].index == index)
            return &session->lane_sets[i];
    slot = &session->lane_sets[session->next_lane_set];
    if (slot->used && session->has_lane_index && slot->index == session->lane_index) {
        session->next_lane_set = (session->next_lane_set + 1) % PN_LANE_SETS;   /* never the one shown now */
        slot = &session->lane_sets[session->next_lane_set];
    }
    session->next_lane_set = (session->next_lane_set + 1) % PN_LANE_SETS;
    slot->used = 1;
    slot->index = index;
    return slot;
}

/* One LaneInformation into set->lanes; a position after the lane's first fields starts the next lane. */
static void add_lane_information(struct pn_lane_set *set, const unsigned char *body, int length)
{
    struct pn_lane *lane = 0;
    int at, i;
    for (at = 0; at < length; at += (int)u16(body + at)) {
        const unsigned char *data = body + at + 4;
        int size = (int)u16(body + at) - 4, id = (int)u16(body + at + 2);
        if (!lane || (id == LANE_POSITION && (lane->status >= 0 || lane->angle_count))) {
            if (set->count >= PN_LANES)
                return;
            lane = &set->lanes[set->count++];
            memset(lane, 0, sizeof *lane);
            lane->position = set->count - 1;
            lane->status = -1;
        }
        if (id == LANE_POSITION)
            lane->position = (int)number(data, size);
        else if (id == LANE_STATUS)
            lane->status = (int)number(data, size);
        else if (id == LANE_ANGLES)
            for (i = 0; i + 2 <= size && lane->angle_count < PN_LANE_ANGLES; i += 2)
                lane->angles[lane->angle_count++] = angle(data + i, 2);
        else if (id == LANE_HIGHLIGHT && size >= 2 && angle(data, 2) != NO_HIGHLIGHT) {
            lane->has_highlight = 1;
            lane->highlight = angle(data, 2);
        }
    }
}

/* The whole set: its lanes replace what was kept under the index. A lane without a status counts as not good. */
static void apply_lane_guidance(struct pn_session *session, const unsigned char *body, int length)
{
    struct pn_lane_set set, *slot;
    int at, i, j, size = 0;
    const unsigned char *data = find_parameter(body, length, LANE_SET_INDEX, &size);
    if (!data)
        return;
    memset(&set, 0, sizeof set);
    for (at = 0; at < length; at += (int)u16(body + at))
        if (u16(body + at + 2) == LANE_INFORMATION && parameters_fit(body + at + 4, (int)u16(body + at) - 4))
            add_lane_information(&set, body + at + 4, (int)u16(body + at) - 4);
    for (i = 0; i < set.count; i++) {
        if (set.lanes[i].status < 0)
            set.lanes[i].status = PN_LANE_NOT_GOOD;
        for (j = i; j > 0 && set.lanes[j - 1].position > set.lanes[j].position; j--) {
            struct pn_lane swap = set.lanes[j];
            set.lanes[j] = set.lanes[j - 1];
            set.lanes[j - 1] = swap;
        }
    }
    slot = lane_set_slot(session, (unsigned)number(data, size));
    set.used = 1;
    set.index = slot->index;
    *slot = set;
}

/* The parameter `wanted` of a list that fits: its data and *size, or 0. The last one wins, as in a Python dict. */
static const unsigned char *find_parameter(const unsigned char *body, int length, unsigned wanted, int *size)
{
    const unsigned char *found = 0;
    int at;
    for (at = 0; at < length; at += (int)u16(body + at))
        if (u16(body + at + 2) == wanted) {
            found = body + at + 4;
            *size = (int)u16(body + at) - 4;
        }
    return found;
}

static const char *filed_title(const struct pn_session *session, unsigned long index)
{
    int i;
    for (i = 0; i < PN_TITLES; i++)
        if (session->titles[i].used && session->titles[i].index == index)
            return session->titles[i].text;
    return "";
}

static void file_title(struct pn_session *session)
{
    struct pn_title *slot = 0;
    int i;
    for (i = 0; i < PN_TITLES; i++)
        if (session->titles[i].used && session->titles[i].index == session->index)
            slot = &session->titles[i];
    if (!slot) {
        slot = &session->titles[session->next_title];
        session->next_title = (session->next_title + 1) % PN_TITLES;
    }
    slot->used = 1;
    slot->index = session->index;
    snprintf(slot->text, sizeof slot->text, "%s", session->title);
}

/* 1 when the message could be read. A title is filed under a queue index only when both came in this message. */
static int apply_now_playing(struct pn_session *session, const unsigned char *body, int length)
{
    int item_size = 0, playback_size = 0, size = 0, index_here;
    const unsigned char *item = find_parameter(body, length, MEDIA_ITEM, &item_size);
    const unsigned char *playback = find_parameter(body, length, PLAYBACK, &playback_size);
    const unsigned char *data;
    if ((item && !parameters_fit(item, item_size)) || (playback && !parameters_fit(playback, playback_size)))
        return 0;
    if (!item)
        item_size = 0;
    if (!playback)
        playback_size = 0;
    if ((data = find_parameter(playback, playback_size, PLAYBACK_QUEUE_COUNT, &size)) != 0) {
        unsigned long count = number(data, size);
        if (!session->has_count || count != session->count) {
            memset(session->titles, 0, sizeof session->titles);
            session->next_title = 0;
        }
        session->has_count = 1;
        session->count = count;
    }
    data = find_parameter(playback, playback_size, PLAYBACK_QUEUE_INDEX, &size);
    index_here = data != 0;
    if (data) {
        session->has_index = 1;
        session->index = number(data, size);
    }
    if ((data = find_parameter(playback, playback_size, PLAYBACK_STATUS, &size)) != 0)
        session->status = (int)number(data, size);
    if ((data = find_parameter(item, item_size, ITEM_TITLE, &size)) != 0) {
        text(session->title, sizeof session->title, data, size);
        if (index_here)
            file_title(session);
    }
    if ((data = find_parameter(item, item_size, ITEM_ARTIST, &size)) != 0)
        text(session->artist, sizeof session->artist, data, size);
    return 1;
}

static void take_packet(struct pn_session *session, unsigned control, const unsigned char *payload, int length)
{
    unsigned message;
    session->packets++;
    if (control & SYN) {
        session->syncs++;
        forget_route(session);
        forget_playing(session);
        return;
    }
    if (length < 6 || payload[0] != 0x40 || payload[1] != 0x40 || (int)u16(payload + 2) != length)
        return;
    if (!parameters_fit(payload + 6, length - 6))
        return;                                 /* a message we cannot read changes nothing */
    message = u16(payload + 4);
    if (message == ROUTE_GUIDANCE_UPDATE)
        apply_route_update(session, payload + 6, length - 6);
    else if (message == MANEUVER_UPDATE)
        apply_maneuver_update(session, payload + 6, length - 6);
    else if (message == LANE_GUIDANCE)
        apply_lane_guidance(session, payload + 6, length - 6);
    else if (message == NOW_PLAYING_UPDATE) {
        session->playing_messages += (unsigned long)apply_now_playing(session, payload + 6, length - 6);
        return;
    } else
        return;
    hold_lanes(session);
    session->guidance_messages++;
}

static void drop(struct pn_session *session, int count)
{
    session->pending_length -= count;
    memmove(session->pending, session->pending + count, (size_t)session->pending_length);
}

/* Takes whole packets off the front of pending; returns when more bytes are needed. */
static void take_pending(struct pn_session *session)
{
    for (;;) {
        unsigned char *p = session->pending;
        int start = 0, length;
        while (start + 1 < session->pending_length && !(p[start] == 0xFF && p[start + 1] == 0x5A))
            start++;
        if (start + 1 >= session->pending_length) {            /* no start mark: keep a trailing FF only */
            int keep = session->pending_length > 0 && p[session->pending_length - 1] == 0xFF;
            drop(session, session->pending_length - keep);
            return;
        }
        drop(session, start);
        if (session->pending_length < LINK_HEADER)
            return;
        length = (int)u16(p + 2);
        if (byte_sum(p, LINK_HEADER) || length < LINK_HEADER || length == LINK_HEADER + 1
                || length > PN_PENDING_BYTES) {
            drop(session, 2);
            continue;
        }
        if (session->pending_length < length)
            return;
        if (length > LINK_HEADER && byte_sum(p + LINK_HEADER, length - LINK_HEADER)) {
            drop(session, 2);
            continue;
        }
        take_packet(session, p[4], p + LINK_HEADER, length > LINK_HEADER ? length - LINK_HEADER - 1 : 0);
        drop(session, length);
    }
}

void pn_feed(struct pn_session *session, const unsigned char *data, int length)
{
    while (length > 0) {
        int room = PN_PENDING_BYTES - session->pending_length;
        int take = length < room ? length : room;
        memcpy(session->pending + session->pending_length, data, (size_t)take);
        session->pending_length += take;
        data += take;
        length -= take;
        take_pending(session);
    }
}

static const struct pn_maneuver *find_maneuver(const struct pn_session *session, unsigned index)
{
    int i;
    for (i = 0; i < PN_MANEUVERS; i++)
        if (session->maneuvers[i].used && session->maneuvers[i].index == index)
            return &session->maneuvers[i];
    return 0;
}

/* The phone's distance text in metres (decimal point or comma), -1 when it is no number or the unit is unknown. */
static long metres(const char *distance, int unit)
{
    static const long milli_per_unit[] = { 1000000, 1609344, 1000, 914, 305 };   /* g_units order */
    long whole = 0, fraction = 0, scale = 1;
    const char *c = distance;
    if (unit < 0 || unit >= UNIT_COUNT || *c < '0' || *c > '9')
        return -1;
    for (; *c >= '0' && *c <= '9' && whole < 1000000; c++)
        whole = whole * 10 + (*c - '0');
    if (*c == '.' || *c == ',')
        for (c++; *c >= '0' && *c <= '9' && scale < 1000; c++) {
            fraction = fraction * 10 + (*c - '0');
            scale *= 10;
        }
    return (whole * milli_per_unit[unit] + fraction * milli_per_unit[unit] / scale) / 1000;
}

int pn_hint(const struct pn_session *session, struct pn_hint *hint)
{
    const struct pn_maneuver *maneuver, *next;
    const char *distance;
    int unit;
    if (!session->have_list || session->unit < 0 || session->unit >= UNIT_COUNT || !session->distance[0])
        return 0;
    maneuver = find_maneuver(session, session->current);
    if (!maneuver || !maneuver->has_type)
        return 0;
    distance = session->distance;
    unit = session->unit;
    /* After a reroute the list starts with a start-of-route marker a few metres ahead: its arrow says nothing. Within
     * PN_START_SKIP_M the next maneuver is shown, with its own distance from the marker, when the phone sent both. */
    next = session->has_next ? find_maneuver(session, session->next) : 0;
    if (maneuver->type == PN_START_ROUTE && next && next->has_type && next->between[0] && next->between_unit >= 0
        && next->between_unit < UNIT_COUNT) {
        long away = metres(session->distance, session->unit);
        if (away >= 0 && away <= PN_START_SKIP_M) {
            maneuver = next;
            distance = next->between;
            unit = next->between_unit;
        }
    }
    memset(hint, 0, sizeof *hint);   /* the caller's is on its stack: a left-over `camera` drew every turn as one */
    hint->arrow = pn_arrow_of(maneuver->type, maneuver->has_angle, maneuver->exit_angle,
                              maneuver->left_traffic);
    hint->exit = pn_exit_of(maneuver->type);
    hint->exit_angle = maneuver->has_angle ? maneuver->exit_angle : pn_arrow_angle(hint->arrow);
    snprintf(hint->distance, sizeof hint->distance, "%s", distance);
    hint->unit = g_units[unit];
    /* The street: the road after the maneuver; without one the phone's sentence for the maneuver, then the road the
     * car is on (last, as it is not where a turn leads). */
    snprintf(hint->road, sizeof hint->road, "%s", maneuver->road[0] ? maneuver->road
             : maneuver->description[0] ? maneuver->description : session->current_road);
    return 1;
}

int pn_unknown_maneuver(const struct pn_session *session, int *type, char *out, size_t capacity)
{
    struct pn_hint hint;
    int i;
    if (!pn_hint(session, &hint))
        return 0;
    for (i = 0; i < PN_MANEUVERS; i++) {
        const struct pn_maneuver *maneuver = &session->maneuvers[i];
        char angle_text[16] = "-";
        if (!maneuver->used || maneuver->index != session->current)
            continue;
        if (pn_arrow_known(maneuver->type))
            return 0;
        if (maneuver->has_angle)
            snprintf(angle_text, sizeof angle_text, "%d", maneuver->exit_angle);
        *type = maneuver->type;
        snprintf(out, capacity, "type=%d (%s) angle=%s params=%s", maneuver->type, pn_maneuver_name(maneuver->type),
                 angle_text, maneuver->params[0] ? maneuver->params : "-");
        return 1;
    }
    return 0;
}

int pn_why(const struct pn_session *session)
{
    struct pn_hint hint;
    int i;
    if (session->route_state == PN_ARRIVED)
        return PN_WHY_ARRIVED;
    if (pn_hint(session, &hint))
        return PN_WHY_HINT;
    if (!session->route_seen)
        return PN_WHY_NOTHING;
    if (session->have_list && session->unit >= 0 && session->unit < UNIT_COUNT && session->distance[0]) {
        for (i = 0; i < PN_MANEUVERS; i++)
            if (session->maneuvers[i].used && session->maneuvers[i].index == session->current)
                break;
        if (i == PN_MANEUVERS || !session->maneuvers[i].has_type)
            return PN_WHY_WAITING;
    }
    return PN_WHY_GAP;
}

int pn_lanes(const struct pn_session *session, struct pn_lane_set *lanes)
{
    const struct pn_lane_set *shown = lanes_shown(session);
    if (!shown && session->has_held && session->have_list && session->held_for == session->current)
        shown = &session->held;
    if (!shown)
        return 0;
    *lanes = *shown;
    return 1;
}

int pn_track(const struct pn_session *session, struct pn_track *track)
{
    int filed;
    if (!session->title[0] || session->status == STOPPED)
        return 0;
    memset(track, 0, sizeof *track);
    snprintf(track->title, sizeof track->title, "%s", session->title);
    snprintf(track->artist, sizeof track->artist, "%s", session->artist);
    track->has_index = session->has_index;
    track->index = session->index;
    track->has_count = session->has_count;
    track->count = session->count;
    filed = session->has_index && !strcmp(filed_title(session, session->index), session->title);
    if (filed && session->index > 0)
        snprintf(track->previous, sizeof track->previous, "%s", filed_title(session, session->index - 1));
    if (filed)
        snprintf(track->following, sizeof track->following, "%s", filed_title(session, session->index + 1));
    return 1;
}

int pn_source_without_guidance(const struct pn_session *session)
{
    return session->source_guides == 0;
}
