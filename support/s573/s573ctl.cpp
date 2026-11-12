/*
 * s573ctl.cpp - Main's side of the per-title control layout (2026-11-11).
 *
 * See s573_ctl.h. This file is the part that touches Main:
 *
 *   s573ctl_poll()          from s573mp3_poll(), on this core only: works the
 *                           layout out again ten times a second and, when it
 *                           changes, replaces the "Define buttons" name list
 *                           (set_ovr_buttons) and has every device's map read
 *                           again, since the map file name follows the layout.
 *   s573_file_tx_note()     from user_io_file_tx(): the index-5 file (the .u6 or
 *                           .cas pack) carries the launcher's trailer in its last
 *                           eight bytes -- the same bytes the fabric looks at.
 *   s573_dir_name()         from menu.cpp: the name for RIGHT / LEFT / DOWN / UP.
 *   s573_map_core_name()    from input.cpp get_map_name(): the core name with the
 *                           layout added, for the drum and guitar layouts.
 *
 * The four call sites are put in by tools/build-hps-mp3.sh (graft stage). All of
 * them do nothing until the poll has run, and the poll runs only for this core.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#ifdef S573_HOST_TEST
#include "tests/host_ctl_stubs.h"
#else
#include "../../user_io.h"
#include "../../input.h"
#include "../../file_io.h"
extern void s573_input_maps_reload(void);          /* appended to input.cpp by the graft */
extern int  s573_core_is_573(void);                 /* s573mp3.cpp */
#endif

#include "s573_ctl.h"

extern void s573_logf(const char *fmt, ...);

static int      active  = 0;        /* the poll has run: this is the 573 core */
static int      trailer = -1;       /* profile byte of the index-5 file's trailer */
static int      profile = -1;       /* the layout in force (-1: not worked out yet) */
static uint64_t next_ms = 0;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

static void apply(int p)
{
    static char names[256];
    const char *b = s573_ctl_buttons(p);
    const char *was = profile < 0 ? "" : s573_ctl_map_suffix(profile);

    /* an empty string gives the list back to the core's CONF_STR (input.cpp get_buttons) */
    snprintf(names, sizeof names, "%s", b ? b : "");
    set_ovr_buttons(names, 0);
    /* a device read its map under the old name: read again under the new one */
#ifndef S573_CTLSVC_MUT_NO_RELOAD
    if (strcmp(was, s573_ctl_map_suffix(p))) s573_input_maps_reload();
#endif
    s573_logf("s573ctl: controls: %s (OSD %u, launcher %d)%s\n", s573_ctl_name(p),
              (unsigned)user_io_status_get("[113:111]"), trailer,
              b ? " -- own button names and input map" : "");
    profile = p;
}

void s573ctl_poll(void)
{
    uint64_t t = now_ms();
    int p;
    active = 1;
    if (t < next_ms) return;
    next_ms = t + 100;
    p = s573_ctl_resolve((unsigned)user_io_status_get("[113:111]"), trailer);
    if (p != profile) apply(p);
}

/* `index` is Main's download index: bits 5:0 the CONF_STR file index, bits 7:6 the
 * extension's position (rtl/emu.sv decodes index 5 on ioctl_index[5:0] too). */
void s573_file_tx_note(const char *name, int index)
{
    uint8_t tail[8];
    fileTYPE f = {};
#ifdef S573_CTLSVC_MUT_IDX_RAW
    if (index != 5 || !name || !s573_core_is_573()) return;
#else
    if ((index & 0x3f) != 5 || !name || !s573_core_is_573()) return;
#endif
    trailer = -1;                                   /* a new index-5 load: as the fabric */
    /* opened the way user_io_file_tx() itself opens it one line later */
    if (!FileOpen(&f, name, 1)) { s573_logf("s573ctl: index-5 file %s: cannot open\n", name); next_ms = 0; return; }
    if (f.size >= 8 && FileSeek(&f, f.size - 8, SEEK_SET) && FileReadAdv(&f, tail, 8) == 8)
        trailer = s573_ctl_trailer_profile(tail, 8);
    FileClose(&f);
    s573_logf("s573ctl: index-5 file %s: %s (%d)\n", name,
              trailer < 0 ? "no layout trailer" : "layout trailer", trailer);
    next_ms = 0;                                    /* take it up on the next pass */
}

const char *s573_dir_name(int dir)
{
    if (!active || profile < 0 || is_menu()) return NULL;
    return s573_ctl_dir_name(profile, dir);
}

const char *s573_map_core_name(const char *core)
{
    static char name[128];
    const char *sfx;
    if (!active || profile < 0 || !core) return core;
    sfx = s573_ctl_map_suffix(profile);
    if (!*sfx) return core;
    snprintf(name, sizeof name, "%s_%s", core, sfx);
    return name;
}
