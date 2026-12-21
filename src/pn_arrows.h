/* pn_arrows.h - display profiles and arrow polygons of nbte.nav as C tables.
 * Generated: python3 -m nbte.nav c-header (nbte-sdk, nbte/nav.py). Do not edit; a host test compares. */
#ifndef PN_ARROWS_H
#define PN_ARROWS_H

#define PN_ARROW_COUNT 6
#define PN_ARROW_POINTS 11
#define PN_PROFILE_COUNT 3

static const char *const pn_arrow_names[PN_ARROW_COUNT] = { "straight", "slight_right", "right", "slight_left", "left", "uturn" };

struct pn_arrow { unsigned char count; short points[PN_ARROW_POINTS][2]; };
struct pn_profile {
    const char *name;
    unsigned char instance, utf16;                 /* utf16: text encoding 00, else 01 (ISO-8859-15) */
    unsigned short area, distance, unit, street, plane, twin;
    struct pn_arrow arrows[PN_ARROW_COUNT];
};

static const struct pn_profile pn_profiles[PN_PROFILE_COUNT] = {
    { "6wb", 0, 0, 0x17, 0x1B, 0x1C, 0x1A, 0x20, 0x1F, {
        { 7, { {110, 20}, {150, 70}, {125, 70}, {125, 140}, {95, 140}, {95, 70}, {70, 70} } },
        { 7, { {187, 48}, {186, 112}, {166, 96}, {121, 150}, {99, 130}, {144, 77}, {124, 61} } },
        { 9, { {95, 140}, {95, 55}, {135, 55}, {135, 35}, {170, 70}, {135, 105}, {135, 85}, {125, 85}, {125, 140} } },
        { 7, { {33, 48}, {34, 112}, {54, 96}, {99, 150}, {121, 130}, {76, 77}, {96, 61} } },
        { 9, { {125, 140}, {125, 55}, {85, 55}, {85, 35}, {50, 70}, {85, 105}, {85, 85}, {95, 85}, {95, 140} } },
        { 11, { {120, 140}, {120, 60}, {100, 60}, {100, 95}, {115, 95}, {87, 130}, {60, 95}, {75, 95}, {75, 35}, {145, 35}, {145, 140} } },
    } },
    { "6wb-hud", 2, 0, 0x17, 0x1B, 0x1C, 0x1A, 0x20, 0x1F, {
        { 7, { {60, 9}, {78, 32}, {66, 32}, {66, 63}, {53, 63}, {53, 32}, {42, 32} } },
        { 7, { {94, 22}, {94, 50}, {85, 43}, {64, 68}, {55, 58}, {75, 35}, {66, 27} } },
        { 9, { {53, 63}, {53, 25}, {71, 25}, {71, 16}, {86, 32}, {71, 47}, {71, 38}, {66, 38}, {66, 63} } },
        { 7, { {25, 22}, {25, 50}, {34, 43}, {55, 68}, {64, 58}, {44, 35}, {53, 27} } },
        { 9, { {66, 63}, {66, 25}, {48, 25}, {48, 16}, {32, 32}, {48, 47}, {48, 38}, {53, 38}, {53, 63} } },
        { 11, { {64, 63}, {64, 27}, {55, 27}, {55, 43}, {62, 43}, {49, 58}, {37, 43}, {44, 43}, {44, 16}, {75, 16}, {75, 63} } },
    } },
    { "6wa", 0, 1, 0x1, 0x3, 0x4, 0x0, 0x5, 0x6, {
        { 7, { {70, 1}, {94, 31}, {79, 31}, {79, 73}, {61, 73}, {61, 31}, {46, 31} } },
        { 7, { {116, 18}, {115, 56}, {103, 47}, {77, 79}, {63, 67}, {90, 35}, {78, 26} } },
        { 9, { {61, 73}, {61, 22}, {85, 22}, {85, 10}, {106, 31}, {85, 52}, {85, 40}, {79, 40}, {79, 73} } },
        { 7, { {24, 18}, {25, 56}, {37, 47}, {63, 79}, {77, 67}, {50, 35}, {62, 26} } },
        { 9, { {79, 73}, {79, 22}, {55, 22}, {55, 10}, {34, 31}, {55, 52}, {55, 40}, {61, 40}, {61, 73} } },
        { 11, { {76, 73}, {76, 25}, {64, 25}, {64, 46}, {73, 46}, {56, 67}, {40, 46}, {49, 46}, {49, 10}, {91, 10}, {91, 73} } },
    } },
};

/* Profiles of a target, by index into pn_profiles; -1 ends the list. */
struct pn_target { const char *name; signed char profiles[PN_PROFILE_COUNT + 1]; };
static const struct pn_target pn_targets[] = {
    { "cluster", { 0, -1 } },
    { "hud", { 1, -1 } },
    { "both", { 0, 1, -1 } },
    { "6wa", { 2, -1 } },
};
#define PN_TARGET_COUNT 4

#endif
