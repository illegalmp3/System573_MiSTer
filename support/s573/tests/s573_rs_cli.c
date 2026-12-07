/* Host driver for s573_resolve.c (support/s573/tests/test_s573_resolve.py):
 *   s573_rs_cli GAMES TMP ITEM...   -> one line per item: ITEM <tab> RC <tab> PATH-or-ERROR
 *   s573_rs_cli GAMES TMP --rom CRC SIZE OUT ITEM...  -> the ROM from the title's zips */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "s573_resolve.h"

static void busy(const char *msg)
{
    printf("BUSY\t1\t");
    for (; *msg; msg++) putchar(*msg == '\n' ? ' ' : *msg);
    putchar('\n');
}

int main(int argc, char **argv)
{
    s573_rs_t e;
    int title, first = 3;
    if (argc < 4) { fprintf(stderr, "usage: %s GAMES TMP ITEM...\n", argv[0]); return 2; }
    memset(&e, 0, sizeof e);
    e.busy = busy;
    snprintf(e.games, sizeof e.games, "%s", argv[1]);
    snprintf(e.tmp, sizeof e.tmp, "%s", argv[2]);
    if (!strcmp(argv[3], "--rom")) first = 7;
    title = s573_rs_title((const char *const *)argv + first, argc - first);
    printf("TITLE\t%d\t%s\n", title, s573_rs_title_set(title));
    if (first == 7) {
        uint8_t *buf;
        unsigned long crc = strtoul(argv[4], NULL, 16), size = strtoul(argv[5], NULL, 0);
        if (!s573_rs_rom(&e, title, (uint32_t)crc, (uint32_t)size, &buf)) { printf("ROM\t-1\t%s\n", e.err); return 1; }
        FILE *f = fopen(argv[6], "wb");
        fwrite(buf, 1, size, f); fclose(f); free(buf);
        printf("ROM\t1\t%s\n", argv[6]);
        return 0;
    }
    for (int i = first; i < argc; i++) {
        char out[2048] = "";
        int rc = s573_rs_item(&e, title, argv[i], out, sizeof out);
        printf("%s\t%d\t%s\n", argv[i], rc, rc < 0 ? e.err : out);
    }
    return 0;
}
