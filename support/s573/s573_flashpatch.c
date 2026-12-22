/* s573_flashpatch.c -- see s573_flashpatch.h. Released under the GNU GPL v2. */
#include <string.h>
#include "s573_flashpatch.h"

/* Three changes. The boot program sums each 128 KB of flash per chip (even bytes, odd
 * bytes; 0x803029c0, the same boot program in every image below) against a table and
 * stops on a difference, so each change puts back in one word what it takes from
 * another.
 *
 * ONLINE: `jal online; nop; bnez v0,+5; nop; jal is_hd_song; move a0; bnez v0,skip`
 * skips a hard-drive song unless the machine is on line. The branch becomes
 * `beq zero,zero,+5` (always taken): -0x40 even, -0x04 odd; its delay slot goes from
 * `sll zero,zero,0` to `sll zero,zero,17` (0x00000440, also a no-op) and adds both.
 *
 * UNLOCK: the end of the test for the songs the on-line service handed out (its caller
 * is the Select Music filter, nothing else): `xori v0,v0,1; jr ra; andi v0,v0,1`,
 * 1 = still locked. The masks become 2 and 0, so it answers 0 = not locked.
 *
 * CASSETTE (GUITAR FREAKS 10th only): the e-Amusement data installer takes only a "JA"
 * cassette (`li v0,'A'; ... beq v1,v0,ok` on the region's second letter); MAME's
 * cassette for the JAB set says "JB", and every version of the installer then stops
 * with SECURITY CASSETTE IS WRONG (session 103, 2026-12-21). Nothing else in the
 * program tests that letter. The branch becomes `beq zero,zero,ok`: -0x62 even; the
 * letter it no longer uses goes from 0x41 to 0xa3: +0x62 even. */
#define ONLINE_LEN 8
#define UNLOCK_LEN 12
static const uint8_t online_from[ONLINE_LEN] = { 0x05,0x00,0x40,0x14, 0x00,0x00,0x00,0x00 };
static const uint8_t unlock_from[UNLOCK_LEN] = { 0x01,0x00,0x42,0x38, 0x08,0x00,0xe0,0x03, 0x01,0x00,0x42,0x30 };
#ifndef S573_FLASHPATCH_MUT_NAIVE
static const uint8_t online_to[ONLINE_LEN]   = { 0x05,0x00,0x00,0x10, 0x40,0x04,0x00,0x00 };
static const uint8_t unlock_to[UNLOCK_LEN]   = { 0x02,0x00,0x42,0x38, 0x08,0x00,0xe0,0x03, 0x00,0x00,0x42,0x30 };
#else                   /* RED: without the balancing word -- the boot checksum changes */
static const uint8_t online_to[ONLINE_LEN]   = { 0x05,0x00,0x00,0x10, 0x00,0x00,0x00,0x00 };
static const uint8_t unlock_to[UNLOCK_LEN]   = { 0x01,0x00,0x42,0x38, 0x08,0x00,0xe0,0x03, 0x00,0x00,0x42,0x30 };
#endif
#define CASS_GAP 0x18           /* from the letter to the branch */
static const uint8_t cass_from[2][4] = { { 0x41,0x00,0x02,0x24 }, { 0x03,0x00,0x62,0x10 } };
#ifndef S573_FLASHPATCH_MUT_NAIVE
static const uint8_t cass_to[2][4]   = { { 0xa3,0x00,0x02,0x24 }, { 0x03,0x00,0x00,0x10 } };
#else
static const uint8_t cass_to[2][4]   = { { 0x41,0x00,0x02,0x24 }, { 0x03,0x00,0x00,0x10 } };
#endif

/* One program version = one row; offsets are places in the .sav, 0-ended. Found and
 * proven with tools/eam_song_filter_emu.py. A set's .sav can hold either version (the
 * game disc, the update disc and the e-Amusement disc each bring a program), so both
 * versions stand for both set names; bytes that do not match are left alone. */
typedef struct { const char *sav[2]; uint32_t online[6], unlock, cass; } prog_t;
static const prog_t progs[] = {
    { { "drmn10m.sav", 0 },              { 0x140f4c, 0x14116c, 0x14d328, 0x14d5ec, 0x14d7b0, 0 }, 0x0b29f4, 0 },
    { { "gtfrk11m.sav", 0 },             { 0x146810, 0x146a30, 0x1536fc, 0x1539c0, 0x153b84, 0 }, 0x0b2438, 0 },
    { { "gtfrk10m.sav", "gtfrk10ma.sav" }, { 0x13f758, 0x14bf1c, 0 }, 0x0b5d18, 0x15c684 },   /* as on d10jba02 */
    { { "gtfrk10m.sav", "gtfrk10ma.sav" }, { 0x14012c, 0x14f358, 0 }, 0x0b5d4c, 0x15d0a0 },   /* JAB, d10jab01 */
    { { "drmn9ma.sav", "drmn9m.sav" },     { 0x13a280, 0x145dd8, 0 }, 0x0b6060, 0 },   /* as on d09jca02 */
    { { "drmn9ma.sav", "drmn9m.sav" },     { 0x13a2e4, 0x14881c, 0 }, 0x0b60a4, 0 },   /* JAB, d09jab01 */
};
#define NPROGS ((int)(sizeof progs / sizeof progs[0]))

static int is_for(const prog_t *p, const char *sav)
{
    return !strcmp(sav, p->sav[0]) || (p->sav[1] && !strcmp(sav, p->sav[1]));
}
static int swap(uint32_t at, uint64_t ofs, uint8_t *buf, int len, const uint8_t *from, const uint8_t *to, int n)
{
    if (at < ofs || at + (uint64_t)n > ofs + (uint64_t)len || memcmp(buf + (at - ofs), from, (size_t)n)) return 0;
    memcpy(buf + (at - ofs), to, (size_t)n);
    return 1;
}
/* both words or neither */
static int swap2(uint32_t at, uint64_t ofs, uint8_t *buf, int len, const uint8_t from[2][4], const uint8_t to[2][4])
{
    uint8_t *p;
    if (!at || at < ofs || at + (uint64_t)CASS_GAP + 4 > ofs + (uint64_t)len) return 0;
    p = buf + (at - ofs);
    if (memcmp(p, from[0], 4) || memcmp(p + CASS_GAP, from[1], 4)) return 0;
    memcpy(p, to[0], 4); memcpy(p + CASS_GAP, to[1], 4);
    return 1;
}
static int apply(const char *sav, uint64_t ofs, uint8_t *buf, int len, int back)
{
    int i, k, n = 0;
    if (!sav || !buf || len <= 0) return 0;
    for (i = 0; i < NPROGS; i++) {
        const prog_t *p = &progs[i];
        if (!is_for(p, sav)) continue;
        for (k = 0; p->online[k]; k++)
            n += swap(p->online[k], ofs, buf, len, back ? online_to : online_from, back ? online_from : online_to, ONLINE_LEN);
        n += swap(p->unlock, ofs, buf, len, back ? unlock_to : unlock_from, back ? unlock_from : unlock_to, UNLOCK_LEN);
        n += swap2(p->cass, ofs, buf, len, back ? cass_to : cass_from, back ? cass_from : cass_to);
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
    int i, k;
    for (i = 0; i < NPROGS; i++)                /* the versions of one set have equally many */
        if (sav && is_for(&progs[i], sav)) { for (k = 0; progs[i].online[k]; k++) ; return k + 1 + (progs[i].cass != 0); }
    return 0;
}
