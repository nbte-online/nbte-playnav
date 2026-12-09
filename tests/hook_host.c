/* hook_host.c - plays mm-ipod's iAP2 driver around src/pn_hook.c (built with -DPN_HOOK_TEST) for
 * tests/test_playnav.py:
 *   hook_host FD      FD is the transport (one end of a socket pair; the test is the phone on the other end)
 * Commands on stdin, one answer line each:
 *   w HEX     the driver writes these bytes with one write()    -> "w RESULT"
 *   r SIZE    the driver reads with a buffer of SIZE bytes       -> "r HEX" ("r" alone at the end of the stream,
 *                                                                  "r !" when the read failed)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

ssize_t pn_hook_read(int fd, void *buffer, size_t n);
ssize_t pn_hook_write(int fd, const void *data, size_t n);

static unsigned char g_bytes[70000];
static char g_line[150000];

int main(int argc, char **argv)
{
    int fd = argc > 1 ? (int)strtol(argv[1], 0, 10) : -1;
    while (fgets(g_line, sizeof g_line, stdin)) {
        if (g_line[0] == 'w') {
            size_t n = 0;
            const char *hex = g_line + 2;
            unsigned byte;
            while (n < sizeof g_bytes && sscanf(hex, "%2x", &byte) == 1) {
                g_bytes[n++] = (unsigned char)byte;
                hex += 2;
            }
            printf("w %ld\n", (long)pn_hook_write(fd, g_bytes, n));
        } else if (g_line[0] == 'r') {
            size_t size = (size_t)strtol(g_line + 2, 0, 10);
            long got, i;
            if (size > sizeof g_bytes)
                size = sizeof g_bytes;
            got = (long)pn_hook_read(fd, g_bytes, size);
            if (got > (long)size) {
                printf("r OVERRUN\n");
                return 2;
            }
            printf(got < 0 ? "r !" : "r ");
            for (i = 0; i < got; i++)
                printf("%02x", g_bytes[i]);
            printf("\n");
        }
        fflush(stdout);
    }
    return 0;
}
