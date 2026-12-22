/*
 * s573resolve.cpp - Main side of the launch-time resolver (s573_resolve.c).
 *
 * Called once, straight after Main has parsed a .mgl (graft step 10 in
 * tools/build-hps-mp3.sh puts the call after mgl_parse() in user_io_init()),
 * before any of its items is loaded. For each load item whose file is NOT in the
 * core's games folder, it asks s573_resolve.c to make the file from the user's
 * MAME romset and points the item at the result. An item whose file is there --
 * every item, for anyone who staged with the Python scripts -- is not touched,
 * so their launches are exactly what they were.
 *
 * Gated on this core (s573_core_is_573: the .mgl <setname> System573). What it
 * did goes to the session log once the log is open (the first poll); a file it
 * could not make is also shown on the OSD, since the core then loads nothing.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../file_io.h"
#include "../../user_io.h"
#include "../../menu.h"
#include "../arcade/mra_loader.h"
#include "s573_resolve.h"
#include "s573_eamuse.h"

extern int  s573_core_is_573(void);                 /* s573mp3.cpp */
extern void s573_logf(const char *fmt, ...);        /* s573mp3.cpp */

static s573_rs_t rs;
static int  rs_title = -1;
static char rs_lines[12][600];
static int  rs_nlines;
static char rs_osd[600];
static char rs_cd[1024];     /* the disc path this launch was pointed at, if made/found here */
static int  rs_flushed = 1;
static int  rs_data;         /* this launcher loads a game's e-Amusement data disc */

static void line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void line(const char *fmt, ...)
{
    va_list ap;
    if (rs_nlines >= (int)(sizeof rs_lines / sizeof rs_lines[0])) return;
    va_start(ap, fmt);
    vsnprintf(rs_lines[rs_nlines++], sizeof rs_lines[0], fmt, ap);
    va_end(ap);
    printf("s573resolve: %s\n", rs_lines[rs_nlines - 1]);
}

void s573_mgl_resolve(void)
{
    mgl_struct *m = mgl_get();
    const char *names[8];
    int n = 0, failed = 0;

    rs_title = -1;
    rs_nlines = 0;
    rs_osd[0] = 0;
    rs_cd[0] = 0;
    rs_data = 0;
    if (!m || !m->count || !s573_core_is_573()) return;
    rs_flushed = 0;
    for (int i = 0; i < m->count && n < 8; i++)
        if (m->item[i].action == MGL_ACTION_LOAD) {
            names[n++] = m->item[i].path;
            if (s573_eamuse_is_data_disc(m->item[i].path)) rs_data = 1;
        }
    rs_title = s573_rs_title(names, n);
    if (rs_title < 0) {
        line("launcher not in the title table: its files load as named");
        return;
    }
    memset(&rs, 0, sizeof rs);
    snprintf(rs.games, sizeof rs.games, "%s", getFullPath(HomeDir()));
    snprintf(rs.tmp, sizeof rs.tmp, "/tmp/s573");
    for (int i = 0; i < m->count; i++) {
        char out[sizeof m->item[i].path];
        int r;
        if (m->item[i].action != MGL_ACTION_LOAD) continue;
        r = s573_rs_item(&rs, rs_title, m->item[i].path, out, sizeof out);
        if (r > 0) {
            line("%s", rs.log);
            if (m->item[i].type == 'S' && m->item[i].index == 1) snprintf(rs_cd, sizeof rs_cd, "%s", out);
            snprintf(m->item[i].path, sizeof m->item[i].path, "%s", out);
        } else if (r < 0) {
            line("%s: NOT MADE -- %s", m->item[i].path, rs.err);
            if (!failed++)
                snprintf(rs_osd, sizeof rs_osd, "%s: %s\n\nPut the MAME romset in\n%s",
                         s573_rs_title_set(rs_title), rs.err, rs.games);
        }
    }
    if (!rs_nlines) line("%s: every file is in the games folder", s573_rs_title_set(rs_title));
}

/* 1: this launcher loads one of the e-Amusement data discs (s573npu.cpp) */
int s573_resolve_launch_data(void) { return rs_data; }

/* the session log opens after this ran: write the lines once it can take them */
void s573resolve_poll(void)
{
    if (rs_flushed) return;
    rs_flushed = 1;
    for (int i = 0; i < rs_nlines; i++) s573_logf("s573resolve: %s\n", rs_lines[i]);
    if (rs_osd[0]) Info(rs_osd, 15000);
}

/* The card reader's boot ROM (885a01.bin) for s573wio.cpp when no 885a01.bin is
 * in the games folder: from this title's zips (the set, its parents, sys573,
 * k573mcr), as MAME finds it. Fills `buf` (the ROM's size). 1 = found. */
int s573_resolve_reader_rom(uint8_t *buf, uint32_t size)
{
    uint8_t *d = NULL;
    if (rs_title < 0 || size != s573_rs_reader_size()) return 0;
    if (!s573_rs_rom(&rs, rs_title, s573_rs_reader_crc(), size, &d)) return 0;
    memcpy(buf, d, size);
    free(d);
    s573_logf("s573resolve: card reader boot ROM from %s's MAME zips\n", s573_rs_title_set(rs_title));
    return 1;
}

/* Which title a mounted CD is, for code that used to read it off the file name
 * (s573msu.cpp: <set>.chd). A staged disc still is <set>.chd; a disc the resolver
 * found in the MAME folder is <disc>.chd (a25jaa02.chd), so for that one the
 * answer is the launcher's set. NULL = not a disc this launch resolved. */
const char *s573_resolve_cd_set(const char *cd)
{
    const char *a, *b;
    if (rs_title < 0 || !rs_cd[0] || !cd || !*cd) return NULL;
    a = strrchr(cd, '/');    a = a ? a + 1 : cd;
    b = strrchr(rs_cd, '/'); b = b ? b + 1 : rs_cd;
    return strcmp(a, b) ? NULL : s573_rs_title_set(rs_title);
}


/* The MP3 descramble scheme for the launched title (s573mp3.cpp sends it to the
 * core as CMD_573_CTRL bit0 on every poll, which also restores it after a core
 * reset). Taken from the launcher's title, so staged and MAME-file setups alike
 * get it; it replaces the OSD option "573 MP3 Descramble" (2026-12-07). */
int s573_resolve_ddrsbm(void)
{
    return s573_rs_title_ddrsbm(rs_title);
}
