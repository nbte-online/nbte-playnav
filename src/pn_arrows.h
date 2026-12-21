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
    unsigned char instance, font;            /* UTF-16BE text; font 1: only what the 6WB draws */
    unsigned short area, distance, unit, street, plane, twin;
    struct pn_arrow arrows[PN_ARROW_COUNT];
};

static const struct pn_profile pn_profiles[PN_PROFILE_COUNT] = {
    { "6wb", 0, 1, 0x17, 0x1B, 0x1C, 0x1A, 0x20, 0x1F, {
        { 7, { {110, 20}, {150, 70}, {125, 70}, {125, 140}, {95, 140}, {95, 70}, {70, 70} } },
        { 7, { {187, 48}, {186, 112}, {166, 96}, {121, 150}, {99, 130}, {144, 77}, {124, 61} } },
        { 9, { {95, 140}, {95, 55}, {135, 55}, {135, 35}, {170, 70}, {135, 105}, {135, 85}, {125, 85}, {125, 140} } },
        { 7, { {33, 48}, {34, 112}, {54, 96}, {99, 150}, {121, 130}, {76, 77}, {96, 61} } },
        { 9, { {125, 140}, {125, 55}, {85, 55}, {85, 35}, {50, 70}, {85, 105}, {85, 85}, {95, 85}, {95, 140} } },
        { 11, { {120, 140}, {120, 60}, {100, 60}, {100, 95}, {115, 95}, {87, 130}, {60, 95}, {75, 95}, {75, 35}, {145, 35}, {145, 140} } },
    } },
    { "6wb-hud", 2, 1, 0x17, 0x1B, 0x1C, 0x1A, 0x20, 0x1F, {
        { 7, { {60, 9}, {78, 32}, {66, 32}, {66, 63}, {53, 63}, {53, 32}, {42, 32} } },
        { 7, { {94, 22}, {94, 50}, {85, 43}, {64, 68}, {55, 58}, {75, 35}, {66, 27} } },
        { 9, { {53, 63}, {53, 25}, {71, 25}, {71, 16}, {86, 32}, {71, 47}, {71, 38}, {66, 38}, {66, 63} } },
        { 7, { {25, 22}, {25, 50}, {34, 43}, {55, 68}, {64, 58}, {44, 35}, {53, 27} } },
        { 9, { {66, 63}, {66, 25}, {48, 25}, {48, 16}, {32, 32}, {48, 47}, {48, 38}, {53, 38}, {53, 63} } },
        { 11, { {64, 63}, {64, 27}, {55, 27}, {55, 43}, {62, 43}, {49, 58}, {37, 43}, {44, 43}, {44, 16}, {75, 16}, {75, 63} } },
    } },
    { "6wa", 0, 0, 0x1, 0x3, 0x4, 0x0, 0x5, 0x6, {
        { 7, { {70, 1}, {94, 31}, {79, 31}, {79, 73}, {61, 73}, {61, 31}, {46, 31} } },
        { 7, { {116, 18}, {115, 56}, {103, 47}, {77, 79}, {63, 67}, {90, 35}, {78, 26} } },
        { 9, { {61, 73}, {61, 22}, {85, 22}, {85, 10}, {106, 31}, {85, 52}, {85, 40}, {79, 40}, {79, 73} } },
        { 7, { {24, 18}, {25, 56}, {37, 47}, {63, 79}, {77, 67}, {50, 35}, {62, 26} } },
        { 9, { {79, 73}, {79, 22}, {55, 22}, {55, 10}, {34, 31}, {55, 52}, {55, 40}, {61, 40}, {61, 73} } },
        { 11, { {76, 73}, {76, 25}, {64, 25}, {64, 46}, {73, 46}, {56, 67}, {40, 46}, {49, 46}, {49, 10}, {91, 10}, {91, 73} } },
    } },
};

/* What the 6WB text font draws: code point ranges (first, last), see nbte.nav.WB_GLYPHS. */
#define PN_WB_GLYPH_RANGES 85
static const unsigned short pn_wb_glyphs[PN_WB_GLYPH_RANGES][2] = {
    {0x20, 0x7E}, {0xA0, 0xAC}, {0xAE, 0x17F}, {0x18F, 0x18F}, {0x192, 0x192}, {0x1A0, 0x1A1},
    {0x1AF, 0x1B0}, {0x218, 0x21B}, {0x237, 0x237}, {0x2BB, 0x2BB}, {0x2C6, 0x2C7}, {0x2C9, 0x2C9},
    {0x2D8, 0x2DD}, {0x37E, 0x37E}, {0x384, 0x38A}, {0x38C, 0x38C}, {0x38E, 0x3A1}, {0x3A3, 0x3CE},
    {0x3D1, 0x3D1}, {0x3D5, 0x3D5}, {0x400, 0x45F}, {0x490, 0x493}, {0x496, 0x497}, {0x49A, 0x49D},
    {0x4A2, 0x4A3}, {0x4AE, 0x4B3}, {0x4B6, 0x4BB}, {0x4C0, 0x4C0}, {0x4D8, 0x4D9}, {0x4E2, 0x4E3},
    {0x4E8, 0x4E9}, {0x4EE, 0x4EF}, {0x591, 0x5A1}, {0x5A3, 0x5C4}, {0x5D0, 0x5EA}, {0x5F0, 0x5F4},
    {0x60C, 0x60F}, {0x61B, 0x61B}, {0x61F, 0x61F}, {0x621, 0x63A}, {0x640, 0x655}, {0x660, 0x6FF},
    {0x900, 0x956}, {0x958, 0x976}, {0x979, 0x97F}, {0xE01, 0xE3A}, {0xE3F, 0xE5B}, {0x2010, 0x2016},
    {0x2018, 0x2027}, {0x2030, 0x2031}, {0x2039, 0x203A}, {0x2044, 0x2044}, {0x2070, 0x2070}, {0x2074, 0x2079},
    {0x207B, 0x207B}, {0x2080, 0x2089}, {0x20AC, 0x20AC}, {0x2103, 0x2103}, {0x2109, 0x2109}, {0x2116, 0x2116},
    {0x2122, 0x2122}, {0x2126, 0x2126}, {0x2153, 0x215F}, {0x2202, 0x2202}, {0x2206, 0x2206}, {0x220F, 0x220F},
    {0x2211, 0x2213}, {0x2215, 0x2215}, {0x2219, 0x221A}, {0x221E, 0x221E}, {0x222B, 0x222B}, {0x2248, 0x2248},
    {0x2260, 0x2260}, {0x2264, 0x2265}, {0x2300, 0x2305}, {0x2380, 0x238B}, {0x25C4, 0x25C4}, {0x25CA, 0x25CA},
    {0xFB01, 0xFB02}, {0xFB50, 0xFBB1}, {0xFBD3, 0xFBFF}, {0xFC5E, 0xFC62}, {0xFDF2, 0xFDF2}, {0xFE70, 0xFE74},
    {0xFE76, 0xFEFC},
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
