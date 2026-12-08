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
    unsigned short area, distance, unit, plane, twin;
    struct pn_arrow arrows[PN_ARROW_COUNT];
};

static const struct pn_profile pn_profiles[PN_PROFILE_COUNT] = {
    { "6wb", 0, 0, 0x17, 0x1B, 0x1C, 0x20, 0x1F, {
        { 7, { {110, 20}, {150, 70}, {125, 70}, {125, 140}, {95, 140}, {95, 70}, {70, 70} } },
        { 7, { {187, 48}, {186, 112}, {166, 96}, {121, 150}, {99, 130}, {144, 77}, {124, 61} } },
        { 9, { {95, 140}, {95, 55}, {135, 55}, {135, 35}, {170, 70}, {135, 105}, {135, 85}, {125, 85}, {125, 140} } },
        { 7, { {33, 48}, {34, 112}, {54, 96}, {99, 150}, {121, 130}, {76, 77}, {96, 61} } },
        { 9, { {125, 140}, {125, 55}, {85, 55}, {85, 35}, {50, 70}, {85, 105}, {85, 85}, {95, 85}, {95, 140} } },
        { 11, { {120, 140}, {120, 60}, {100, 60}, {100, 95}, {115, 95}, {87, 130}, {60, 95}, {75, 95}, {75, 35}, {145, 35}, {145, 140} } },
    } },
    { "6wb-hud", 2, 0, 0x17, 0x1B, 0x1C, 0x20, 0x1F, {
        { 7, { {60, 9}, {78, 32}, {66, 32}, {66, 63}, {53, 63}, {53, 32}, {42, 32} } },
        { 7, { {94, 22}, {94, 50}, {85, 43}, {64, 68}, {55, 58}, {75, 35}, {66, 27} } },
        { 9, { {53, 63}, {53, 25}, {71, 25}, {71, 16}, {86, 32}, {71, 47}, {71, 38}, {66, 38}, {66, 63} } },
        { 7, { {25, 22}, {25, 50}, {34, 43}, {55, 68}, {64, 58}, {44, 35}, {53, 27} } },
        { 9, { {66, 63}, {66, 25}, {48, 25}, {48, 16}, {32, 32}, {48, 47}, {48, 38}, {53, 38}, {53, 63} } },
        { 11, { {64, 63}, {64, 27}, {55, 27}, {55, 43}, {62, 43}, {49, 58}, {37, 43}, {44, 43}, {44, 16}, {75, 16}, {75, 63} } },
    } },
    { "6wa", 0, 1, 0x1, 0x3, 0x4, 0x5, 0x6, {
        { 7, { {120, 31}, {144, 61}, {129, 61}, {129, 103}, {111, 103}, {111, 61}, {96, 61} } },
        { 7, { {166, 48}, {165, 86}, {153, 77}, {127, 109}, {113, 97}, {140, 65}, {128, 56} } },
        { 9, { {111, 103}, {111, 52}, {135, 52}, {135, 40}, {156, 61}, {135, 82}, {135, 70}, {129, 70}, {129, 103} } },
        { 7, { {74, 48}, {75, 86}, {87, 77}, {113, 109}, {127, 97}, {100, 65}, {112, 56} } },
        { 9, { {129, 103}, {129, 52}, {105, 52}, {105, 40}, {84, 61}, {105, 82}, {105, 70}, {111, 70}, {111, 103} } },
        { 11, { {126, 103}, {126, 55}, {114, 55}, {114, 76}, {123, 76}, {106, 97}, {90, 76}, {99, 76}, {99, 40}, {141, 40}, {141, 103} } },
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
