/* pn_layout.c - where the owner put the hint on the HUD: layout.conf read and written (see pn_layout.h). Pure: no
 * I/O, shared by the daemon and the settings screen (libPlayNav.so). */
#include "qnxmini.h"            /* snprintf, strtol on both builds */
#include "pn_layout.h"

struct pn_layout pn_layout = { 0, 0, 100, 0, 0, 0, 18 };

void pn_layout_defaults(struct pn_layout *l)
{
    l->arrow_x = l->arrow_y = 0;
    l->arrow_size = 100;
    l->digits = 0;
    l->digits_x = 0;                 /* from the visible edge: add_digits skips the 6WA's cut at x 10 */
    l->digits_y = 0;
    l->digits_size = 18;             /* checked on the 6WB HUD (tools/emu.py shot hud): above the arrow, as tall as
                                      * the display's own "300 m" */
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

int pn_layout_set(struct pn_layout *l, const char *key, const char *value)
{
    static const struct { const char *key; int lo, hi; } keys[7] = {
        { "arrow_x", -40, 40 }, { "arrow_y", -40, 40 }, { "arrow_size", 60, 140 }, { "digits", 0, 1 },
        { "digits_x", 0, 120 }, { "digits_y", 0, 90 }, { "digits_size", 8, 40 } };
    int *fields[7];
    char *end;
    long v;
    int i;
    fields[0] = &l->arrow_x; fields[1] = &l->arrow_y; fields[2] = &l->arrow_size; fields[3] = &l->digits;
    fields[4] = &l->digits_x; fields[5] = &l->digits_y; fields[6] = &l->digits_size;
    for (i = 0; i < 7; i++)
        if (!strcmp(key, keys[i].key))
            break;
    if (i == 7)
        return -1;
    if (!strcmp(value, "on") || !strcmp(value, "off")) {
        v = value[1] == 'n';
    } else {
        v = strtol(value, &end, 10);
        if (end == value)
            return -1;
    }
    *fields[i] = clamp(v < -1000 ? -1000 : v > 1000 ? 1000 : (int)v, keys[i].lo, keys[i].hi);
    return 0;
}

void pn_layout_parse(struct pn_layout *l, const char *text)
{
    char key[16], value[16];
    pn_layout_defaults(l);
    while (text && *text) {
        const char *eol = strchr(text, '\n'), *eq, *p;
        int n = eol ? (int)(eol - text) : (int)strlen(text), k = 0, v = 0;
        eq = memchr(text, '=', (size_t)n);
        if (eq && text[0] != '#') {
            for (p = text; p < eq && k < (int)sizeof key - 1; p++)
                if (*p != ' ' && *p != '\t' && *p != '\r')
                    key[k++] = *p;
            for (p = eq + 1; p < text + n && v < (int)sizeof value - 1; p++)
                if (*p != ' ' && *p != '\t' && *p != '\r')
                    value[v++] = *p;
            key[k] = value[v] = 0;
            pn_layout_set(l, key, value);
        }
        text = eol ? eol + 1 : 0;
    }
}

int pn_layout_format(const struct pn_layout *l, char *out, int capacity)
{
    int n = snprintf(out, (size_t)capacity, "arrow_x=%d\narrow_y=%d\narrow_size=%d\ndigits=%s\ndigits_x=%d\n"
                     "digits_y=%d\ndigits_size=%d\n", l->arrow_x, l->arrow_y, l->arrow_size, l->digits ? "on" : "off",
                     l->digits_x, l->digits_y, l->digits_size);
    return n >= 0 && n < capacity ? n : -1;
}

