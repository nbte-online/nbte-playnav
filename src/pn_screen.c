/* pn_screen.c - see pn_screen.h. */
#include "pn_screen.h"

/* ---- PPM ---------------------------------------------------------------------------------------------------- */

static unsigned char g_ppm[PN_PPM_MAX + 64];

static int header_number(const unsigned char *data, int size, int *at)
{
    int value = 0, digits = 0;
    while (*at < size && (data[*at] == ' ' || data[*at] == '\n' || data[*at] == '\r' || data[*at] == '\t'
                          || data[*at] == '#')) {
        if (data[*at] == '#')
            while (*at < size && data[*at] != '\n')
                ++*at;
        else
            ++*at;
    }
    while (*at < size && data[*at] >= '0' && data[*at] <= '9' && digits++ < 6)
        value = value * 10 + data[(*at)++] - '0';
    return digits ? value : -1;
}

int pn_ppm_load(const char *path, struct pn_frame *frame)
{
    int fd = open(path, O_RDONLY), size = 0, got, at = 2, width, height, top;
    if (fd < 0)
        return -1;
    while (size < (int)sizeof g_ppm && (got = (int)read(fd, g_ppm + size, sizeof g_ppm - (size_t)size)) > 0)
        size += got;
    close(fd);
    if (size < 8 || g_ppm[0] != 'P' || g_ppm[1] != '6')
        return -1;
    width = header_number(g_ppm, size, &at);
    height = header_number(g_ppm, size, &at);
    top = header_number(g_ppm, size, &at);
    if (width <= 0 || height <= 0 || top != 255 || at >= size || (long)width * height * 3 > size - at - 1)
        return -1;
    frame->data = g_ppm + at + 1;
    frame->width = width;
    frame->height = height;
    frame->stride = width * 3;
    frame->pixels = PN_PIXELS_RGB;
    return 0;
}

int pn_ppm_save(const char *path, const struct pn_frame *frame, int x, int y, int width, int height)
{
    static unsigned char row[1920 * 3];
    char temporary[260], header[48];
    int fd, i, k, ok = 1, length;
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > frame->width || y + height > frame->height
            || width > 1920)
        return -1;
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    length = snprintf(header, sizeof header, "P6\n%d %d\n255\n", width, height);
    ok = write(fd, header, (size_t)length) == length;
    for (i = 0; ok && i < height; i++) {
        const unsigned char *p = frame->data + (long)(y + i) * frame->stride;
        for (k = 0; k < width; k++) {
            const unsigned char *q = p + (long)(x + k) * (frame->pixels == PN_PIXELS_RGB ? 3 : 4);
            row[k * 3] = frame->pixels == PN_PIXELS_RGB ? q[0] : q[2];
            row[k * 3 + 1] = q[1];
            row[k * 3 + 2] = frame->pixels == PN_PIXELS_RGB ? q[2] : q[0];
        }
        ok = write(fd, row, (size_t)width * 3) == (ssize_t)width * 3;
    }
    close(fd);
    if (!ok || rename(temporary, path) != 0) {
        unlink(temporary);
        return -1;
    }
    return 0;
}

/* ---- libscreen ---------------------------------------------------------------------------------------------- */

#define DISPLAY_MANAGER_CONTEXT (1 << 3)
#define PROPERTY_BUFFER_SIZE 5
#define PROPERTY_FORMAT 14
#define PROPERTY_POINTER 34
#define PROPERTY_RENDER_BUFFERS 37
#define PROPERTY_SIZE 40
#define PROPERTY_STRIDE 44
#define PROPERTY_USAGE 48
#define PROPERTY_DISPLAY_COUNT 59
#define PROPERTY_DISPLAYS 60
#define FORMAT_RGBA8888 8
#define USAGE_READ (1 << 1)
#define USAGE_NATIVE (1 << 3)
#define MAX_DISPLAYS 8

typedef void *handle;
static struct {
    int (*create_context)(handle *, int);
    int (*context_iv)(handle, int, int *);
    int (*context_pv)(handle, int, void **);
    int (*display_iv)(handle, int, int *);
    int (*create_pixmap)(handle *, handle);
    int (*pixmap_set_iv)(handle, int, const int *);
    int (*create_pixmap_buffer)(handle);
    int (*pixmap_pv)(handle, int, void **);
    int (*buffer_pv)(handle, int, void **);
    int (*buffer_iv)(handle, int, int *);
    int (*read_display)(handle, handle, int, const int *, int);
} g_api;
static handle g_context, g_display, g_buffer;
static unsigned char *g_pixels;
static int g_width, g_height, g_stride;

static int watched(int result)
{
    alarm(0);
    return result;
}

#define WATCH(call) (alarm(PN_SCREEN_WATCHDOG_S), watched(call))

int pn_screen_open(char *why, size_t capacity)
{
    static const char *const names[] = { "screen_create_context", "screen_get_context_property_iv",
        "screen_get_context_property_pv", "screen_get_display_property_iv", "screen_create_pixmap",
        "screen_set_pixmap_property_iv", "screen_create_pixmap_buffer", "screen_get_pixmap_property_pv",
        "screen_get_buffer_property_pv", "screen_get_buffer_property_iv", "screen_read_display" };
    void **slots = (void **)&g_api, *displays[MAX_DISPLAYS], *buffers[2] = { 0, 0 }, *library;
    handle pixmap;
    int count = 0, i, best = -1, best_area = 0, usage = USAGE_READ | USAGE_NATIVE, format = FORMAT_RGBA8888, size[2];
    library = dlopen("libscreen.so.1", QM_RTLD_NOW);
    if (!library)
        library = dlopen("libscreen.so", QM_RTLD_NOW);
    if (!library) {
        snprintf(why, capacity, "no libscreen");
        return -1;
    }
    for (i = 0; i < (int)(sizeof names / sizeof names[0]); i++)
        if (!(slots[i] = dlsym(library, names[i]))) {
            snprintf(why, capacity, "libscreen has no %s", names[i]);
            return -1;
        }
    if (WATCH(g_api.create_context(&g_context, DISPLAY_MANAGER_CONTEXT)) != 0) {
        snprintf(why, capacity, "no display manager context");
        return -1;
    }
    if (WATCH(g_api.context_iv(g_context, PROPERTY_DISPLAY_COUNT, &count)) != 0 || count <= 0) {
        snprintf(why, capacity, "no displays");
        return -1;
    }
    if (count > MAX_DISPLAYS)
        count = MAX_DISPLAYS;
    if (WATCH(g_api.context_pv(g_context, PROPERTY_DISPLAYS, displays)) != 0) {
        snprintf(why, capacity, "displays not listed");
        return -1;
    }
    for (i = 0; i < count; i++)
        if (WATCH(g_api.display_iv(displays[i], PROPERTY_SIZE, size)) == 0 && size[0] * size[1] > best_area
                && size[0] <= 1920 && size[1] <= 1080)
            best = i, best_area = size[0] * size[1], g_width = size[0], g_height = size[1];
    if (best < 0) {
        snprintf(why, capacity, "no display size");
        return -1;
    }
    g_display = displays[best];
    size[0] = g_width, size[1] = g_height;
    if (WATCH(g_api.create_pixmap(&pixmap, g_context)) != 0
            || WATCH(g_api.pixmap_set_iv(pixmap, PROPERTY_USAGE, &usage)) != 0
            || WATCH(g_api.pixmap_set_iv(pixmap, PROPERTY_FORMAT, &format)) != 0
            || WATCH(g_api.pixmap_set_iv(pixmap, PROPERTY_BUFFER_SIZE, size)) != 0
            || WATCH(g_api.create_pixmap_buffer(pixmap)) != 0
            || WATCH(g_api.pixmap_pv(pixmap, PROPERTY_RENDER_BUFFERS, buffers)) != 0 || !buffers[0]) {
        snprintf(why, capacity, "no pixmap");
        return -1;
    }
    g_buffer = buffers[0];
    if (WATCH(g_api.buffer_pv(g_buffer, PROPERTY_POINTER, (void **)&g_pixels)) != 0 || !g_pixels
            || WATCH(g_api.buffer_iv(g_buffer, PROPERTY_STRIDE, &g_stride)) != 0 || g_stride < g_width * 4) {
        snprintf(why, capacity, "pixmap not readable");
        return -1;
    }
    snprintf(why, capacity, "display %d of %d, %dx%d", best + 1, count, g_width, g_height);
    return 0;
}

int pn_screen_grab(struct pn_frame *frame)
{
    if (!g_pixels || WATCH(g_api.read_display(g_display, g_buffer, 0, 0, 0)) != 0)
        return -1;
    frame->data = g_pixels;
    frame->width = g_width;
    frame->height = g_height;
    frame->stride = g_stride;
    frame->pixels = PN_PIXELS_BGRX;
    return 0;
}

/* Base64 of `length` bytes (a multiple of 3 except at the end) into out; the characters written. */
static int base64(const unsigned char *in, int length, char *out)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i, n = 0;
    for (i = 0; i < length; i += 3) {
        unsigned v = (unsigned)in[i] << 16 | (i + 1 < length ? (unsigned)in[i + 1] << 8 : 0)
                     | (i + 2 < length ? in[i + 2] : 0);
        out[n++] = digits[v >> 18 & 63];
        out[n++] = digits[v >> 12 & 63];
        out[n++] = i + 1 < length ? digits[v >> 6 & 63] : '=';
        out[n++] = i + 2 < length ? digits[v & 63] : '=';
    }
    return n;
}

/* Writes bytes through a 57-byte line buffer: each full buffer becomes one 76-character base64 line. */
struct base64_writer {
    int fd, ok, used;
    unsigned char pending[57];
};

static void base64_flush(struct base64_writer *w)
{
    char line[80];
    int n;
    if (!w->used)
        return;
    n = base64(w->pending, w->used, line);
    line[n++] = '\n';
    w->ok = w->ok && write(w->fd, line, (size_t)n) == n;
    w->used = 0;
}

static void base64_put(struct base64_writer *w, const unsigned char *data, int length)
{
    while (length-- > 0) {
        w->pending[w->used++] = *data++;
        if (w->used == (int)sizeof w->pending)
            base64_flush(w);
    }
}

int pn_ppm_save_text(const char *path, const struct pn_frame *frame, int shrink)
{
    static const char note[] = "# PlayNav: a CarPlay frame, PPM in base64. "
                               "Decode: tail -n +2 FILE | base64 -d > f.ppm\n";
    char temporary[260], header[48];
    struct base64_writer w;
    int width, height, i, k, length;
    if (shrink < 1 || frame->width < shrink || frame->height < shrink)
        return -1;
    width = frame->width / shrink;
    height = frame->height / shrink;
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    w.fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (w.fd < 0)
        return -1;
    w.used = 0;
    w.ok = write(w.fd, note, sizeof note - 1) == (ssize_t)(sizeof note - 1);
    length = snprintf(header, sizeof header, "P6\n%d %d\n255\n", width, height);
    base64_put(&w, (const unsigned char *)header, length);
    for (i = 0; w.ok && i < height; i++) {
        const unsigned char *p = frame->data + (long)i * shrink * frame->stride;
        for (k = 0; k < width; k++) {
            const unsigned char *q = p + (long)k * shrink * (frame->pixels == PN_PIXELS_RGB ? 3 : 4);
            unsigned char rgb[3];
            rgb[0] = frame->pixels == PN_PIXELS_RGB ? q[0] : q[2];
            rgb[1] = q[1];
            rgb[2] = frame->pixels == PN_PIXELS_RGB ? q[2] : q[0];
            base64_put(&w, rgb, 3);
        }
    }
    base64_flush(&w);
    close(w.fd);
    if (!w.ok || rename(temporary, path) != 0) {
        unlink(temporary);
        return -1;
    }
    return 0;
}
