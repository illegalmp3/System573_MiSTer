/* s573_flashpatch.c -- see s573_flashpatch.h. Released under the GNU GPL v2. */
#include <string.h>
#include "s573_flashpatch.h"

#define N 8
typedef struct { const char *sav; uint32_t ofs; uint8_t from[N], to[N]; } place_t;

/* drmn10m, GAME.DAT 2004-03-25: `jal online; nop; bnez v0,+5; nop; jal is_hd_song;
 * move a0; bnez v0,skip` -- five places skip a hard-drive song unless on line
 * (0x80028678). The branch becomes `beq zero,zero,+5`: always taken.
 *
 * The boot program sums each 128 KB of flash per chip (even bytes, odd bytes;
 * 0x803029c0) against a table and stops on a difference. `bnez`->`beq` takes 0x40
 * from the even sum and 0x04 from the odd one, so the branch's delay slot changes
 * from `sll zero,zero,0` to `sll zero,zero,17` (0x00000440, also a no-op), which
 * puts both back. */
#ifndef S573_FLASHPATCH_MUT_NAIVE
#define ONLINE_FROM { 0x05,0x00,0x40,0x14, 0x00,0x00,0x00,0x00 }
#define ONLINE_TO   { 0x05,0x00,0x00,0x10, 0x40,0x04,0x00,0x00 }
#else                   /* RED: the branch alone -- the boot checksum changes */
#define ONLINE_FROM { 0x05,0x00,0x40,0x14, 0x00,0x00,0x00,0x00 }
#define ONLINE_TO   { 0x05,0x00,0x00,0x10, 0x00,0x00,0x00,0x00 }
#endif
static const place_t places[] = {
    { "drmn10m.sav", 0x140f4c, ONLINE_FROM, ONLINE_TO },    /* 0x800f074c ranking list */
    { "drmn10m.sav", 0x14116c, ONLINE_FROM, ONLINE_TO },    /* 0x800f096c ranking list */
    { "drmn10m.sav", 0x14d328, ONLINE_FROM, ONLINE_TO },    /* 0x800fcb28 Select Music */
    { "drmn10m.sav", 0x14d5ec, ONLINE_FROM, ONLINE_TO },    /* 0x800fcdec Select Music */
    { "drmn10m.sav", 0x14d7b0, ONLINE_FROM, ONLINE_TO },    /* 0x800fcfb0 Select Music */
};
#define NPLACES ((int)(sizeof places / sizeof places[0]))

static int apply(const char *sav, uint64_t ofs, uint8_t *buf, int len, int back)
{
    int i, n = 0;
    if (!sav || !buf || len < N) return 0;
    for (i = 0; i < NPLACES; i++) {
        const place_t *p = &places[i];
        const uint8_t *from = back ? p->to : p->from, *to = back ? p->from : p->to;
        if (p->ofs < ofs || p->ofs + N > ofs + (uint64_t)len || strcmp(sav, p->sav)) continue;
        if (memcmp(buf + (p->ofs - ofs), from, N)) continue;
        memcpy(buf + (p->ofs - ofs), to, N);
        n++;
    }
    return n;
}
int s573_flashpatch_read(const char *sav, uint64_t ofs, uint8_t *buf, int len)  { return apply(sav, ofs, buf, len, 0); }
int s573_flashpatch_write(const char *sav, uint64_t ofs, uint8_t *buf, int len)
{
#ifdef S573_FLASHPATCH_MUT_NO_UNDO
    (void)sav; (void)ofs; (void)buf; (void)len; return 0;      /* RED: the change reaches the file */
#else
    return apply(sav, ofs, buf, len, 1);
#endif
}
int s573_flashpatch_count(const char *sav)
{
    int i, n = 0;
    for (i = 0; i < NPLACES; i++) if (sav && !strcmp(sav, places[i].sav)) n++;
    return n;
}
