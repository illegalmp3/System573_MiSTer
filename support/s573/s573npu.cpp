/* -----------------------------------------------------------------------------
 * s573npu.cpp - the e-Amusement Network PCB Unit in PCMCIA slot 2
 *
 * GuitarFreaks 11thMIX and drummania 10thMIX reach e-AMUSEMENT through a separate
 * computer cabled into PCMCIA slot 2 (MAME bus/pccard/k573npu: a stub; NaokiS28's
 * documentation: "memory mapped only"). The fabric gives the game the unit's
 * register window (rtl/s573_npu.v) and carries it to CMD_573_NPU (0x65); the unit
 * itself is s573_npu.c, read out of the game's driver and of the program the game
 * uploads into the unit. This file plugs it in.
 *
 * STAGE 1 (2026-12-14), OPT-IN: the unit is plugged in only for the four games
 * with hard-drive songs, and only when /media/fat/s573mp3.debug has the line `npu=1`. It brings
 * the unit up as the game expects -- reset, handshake, link self test, upload and
 * start of the unit's program, its first ping, its identity.
 *
 * STAGE 2 (2026-12-21): the unit's hard drive is a folder beside the title's
 * files, games/System573/<title>.hdd/ (s573_npufs.c): the game formats it,
 * installs its e-Amusement song data into it from the e-Amusement disc and reads
 * it back. Every file request is logged (`s573npu: fs ...`). Other socket requests
 * are still answered with an error. With no `npu=1` the slot stays empty, exactly
 * as before.
 *
 * Docs: docs/2026-12-14-e-amusement-network-unit-research.md.
 * Released under the GNU GPL v2.
 * ---------------------------------------------------------------------------- */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>

#include "../../spi.h"
#include "../../user_io.h"
#include "../../menu.h"      /* GetIdx_S: the CD image Main mounted */

#include "s573_npu.h"
#include "s573_npufs.h"
#include "s573_flashpatch.h"

extern void s573_logf(const char *fmt, ...);
extern int  s573_opt_npu(void);                            /* s573mp3.cpp: npu=1 */
extern const char *s573_resolve_cd_set(const char *cd);    /* s573resolve.cpp */

/* MAME ksys573.cpp: `// KONAMI_573_NETWORK_PCB_UNIT(config, "k573npu");` in the
 * gtfrk10m, gtfrk11m, drmn9m and drmn10m machine configs. The unit's driver in all
 * four programs is the same code, and so is the program they upload to it. */
/* Each disc by the name it is mounted under -- the set's own (gtfrk10m.chd) or MAME's
 * name for it (a launcher for the e-Amusement data disc, MAME region "install") -> the
 * drive it goes with. The two versions of a game share one: the data disc is the same. */
static const char *const unit_discs[][2] = {
    { "gtfrk10m", "gtfrk10m" }, { "gtfrk10ma", "gtfrk10m" }, { "d10jaa02", "gtfrk10m" }, { "d10jab01", "gtfrk10m" }, { "d10jba02", "gtfrk10m" },
    { "gtfrk11m", "gtfrk11m" }, { "d39jaa02", "gtfrk11m" }, { "d39jba02", "gtfrk11m" },
    { "drmn9m", "drmn9m" },     { "drmn9ma", "drmn9m" },    { "d09jaa02", "drmn9m" },   { "d09jab01", "drmn9m" },   { "d09jca02", "drmn9m" },
    { "drmn10m", "drmn10m" },   { "d40jaa02", "drmn10m" },  { "d40jca02", "drmn10m" },
    { 0, 0 }
};

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

static npu_t    unit;
static npufs_t  drive;
static char     drive_title[64];
static int      inited, old_rtl, decided, fitted;
static char     cd_seen[1024];
static uint64_t decide_after_ms, next_summary_ms;
static uint32_t last_in, last_out, last_unknown, last_up;
static int      last_state = -1;

static void     io_begin(void *c) { (void)c; EnableIO(); }
static uint16_t io_xfer(void *c, uint16_t d) { (void)c; return spi_w(d); }
static void     io_end(void *c) { (void)c; DisableIO(); }
static const npu_io_t IO = { 0, io_begin, io_xfer, io_end };

/* ---- "e-Amusement songs saved" -------------------------------------------------
 * The installer writes its last file before it says INSTALLATION COMPLETED, so the
 * launcher may be changed from then on: what Main wrote is with Linux, which outlives
 * the core. Power is another matter -- Linux may hold the last of it for half a
 * minute. So once the drive has been quiet for 10 s, have Linux write it all out (on
 * a thread: it can take seconds) and say so, as "Flash saved" does for the flash. */
static volatile int   sync_state;          /* 0 idle, 1 running, 2 done */
static uint32_t       sync_bytes;
static int            sync_ok;
static uint64_t       sync_t0;
static char           sync_root[400];
static void *sync_main(void *)
{
    int fd = open(sync_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    sync_ok = fd >= 0 && syncfs(fd) == 0;
    if (fd >= 0) close(fd);
    __sync_synchronize();
    sync_state = 2;
    return 0;
}
static void drive_saver(uint64_t now)
{
    uint32_t n;
    if (sync_state == 2) {
        s573_logf("s573npu: drive: %u bytes written, on the disk now (%s, %u ms)\n", (unsigned)sync_bytes,
                  sync_ok ? "synced" : "SYNC FAILED", (unsigned)(now - sync_t0));
        if (sync_bytes >= 1000000)                      /* an install, not a one-line file */
            Info(sync_ok ? "e-Amusement songs saved" : "e-Amusement songs: disk error", 10000);
        sync_state = 0;
    }
    if (sync_state == 0 && (n = npufs_settled(&drive, now, NPUFS_QUIET_MS))) {
        pthread_t th;
        sync_bytes = n; sync_t0 = now;
        snprintf(sync_root, sizeof sync_root, "%s", drive.root);
        sync_state = 1;
        if (pthread_create(&th, 0, sync_main, 0)) sync_main(0); else pthread_detach(th);
    }
}

static void decide(void)
{
    const char *cd = GetIdx_S(1), *b, *e;
    char stem[64];
    size_t n;
    int i, title = 0;
    decided = 1;
    fitted = 0;
    if (cd && *cd) {
        b = strrchr(cd, '/'); b = b ? b + 1 : cd;
        if (s573_resolve_cd_set(cd)) b = s573_resolve_cd_set(cd);
        e = strrchr(b, '.'); n = e ? (size_t)(e - b) : strlen(b);
        if (n >= sizeof stem) n = sizeof stem - 1;
        memcpy(stem, b, n); stem[n] = 0;
        for (i = 0; unit_discs[i][0]; i++) if (!strcmp(stem, unit_discs[i][0])) { title = 1; snprintf(drive_title, sizeof drive_title, "%s", unit_discs[i][1]); }
    } else {
        snprintf(stem, sizeof stem, "%s", "(no CD)");
    }
    fitted = title && s573_opt_npu();
    if (title)
        s573_logf("s573npu: %s: e-Amusement network unit %s\n", stem,
                  fitted ? "plugged into PCMCIA slot 2 (npu=1, stage 2)" : "NOT plugged in (add npu=1 to s573mp3.debug to try it)");
    if (fitted) {
        /* the drive: <...>/games/System573/<title>.hdd, beside the title's files
         * (Main's CD path is relative to /media/fat: ../usb1/games/System573/x.chd) */
        char root[400];
        const char *g = strstr(cd, "/System573/");
        if (g) snprintf(root, sizeof root, "/media/fat/%.*s/System573/%s.hdd", (int)(g - cd), cd, drive_title);
        else snprintf(root, sizeof root, "/media/fat/games/System573/%s.hdd", drive_title);
        npufs_close_all(&drive);
        npufs_init(&drive, root, "/tmp/s573npu-ram");      /* the unit's RAM disk: formatted at every start */
        drive.verbose = 1;
        unit.fs = &drive;
        s573_logf("s573npu: hard drive: %s\n", root);
    } else {
        unit.fs = 0;
    }
}

void s573npu_poll(void)
{
    uint64_t now = mono_ms();
    const char *cd, *nt;

    if (old_rtl) return;
    if (!inited) {
        /* a fixed identity for now: a locally administered MAC, a serial number
         * the game turns into its PCB id ("0140" + hex) */
        static const uint8_t serial[6] = { 0x57, 0x35, 0x73, 0x00, 0x00, 0x01 };
        static const uint8_t mac[6]    = { 0x02, 0x00, 0x57, 0x35, 0x73, 0x01 };
        npu_init(&unit, serial, mac);
        inited = 1;
    }

    /* which title: once Main has mounted the CD, and again whenever a launcher
     * mounts another (as s573msu.cpp) */
    cd = GetIdx_S(1);
    if (!cd) cd = "";
    if (decided && strcmp(cd, cd_seen) != 0) { decided = 0; decide_after_ms = 0; }
    if (!decided) {
        if (!decide_after_ms) decide_after_ms = now + 10000;
        if (*cd || now >= decide_after_ms) {
            snprintf(cd_seen, sizeof cd_seen, "%s", cd);
            decide();
            npu_set_fitted(&unit, 0);
            npu_set_fitted(&unit, fitted);
        }
    }

    if (npu_service(&unit, &IO) < 0) {
        old_rtl = 1;
        s573_logf("s573npu: this core has no network unit window (CMD 0x65 unanswered) -- off\n");
        return;
    }
    {                                               /* the file requests, as the game made them */
        const char *l = npufs_take_log(&drive), *e;
        while (*l) {
            e = strchr(l, '\n'); if (!e) e = l + strlen(l);
            s573_logf("s573npu: fs %.*s\n", (int)(e - l), l);
            l = *e ? e + 1 : e;
        }
    }
    while (*(nt = npu_take_note(&unit))) {
        s573_logf("s573%s\n", nt);
        break;
    }
    if (unit.state != last_state) last_state = unit.state;
    if (fitted) drive_saver(now);

    if (fitted && now >= next_summary_ms) {
        if (unit.pkts_in != last_in || unit.pkts_out != last_out || unit.unknown != last_unknown || unit.upload_bytes != last_up)
            s573_logf("s573npu: 10 s: state %s; packets in %u, out %u; %u not served yet (last type %02x); "
                      "%u bytes uploaded, program at %08x; link test %u words; %u resets; %u pings answered\n",
                      npu_state_name(unit.state), (unsigned)unit.pkts_in, (unsigned)unit.pkts_out,
                      (unsigned)unit.unknown, unit.last_unknown, (unsigned)unit.upload_bytes,
                      (unsigned)unit.exec_addr, (unsigned)unit.link_in, (unsigned)unit.resets,
                      (unsigned)unit.pings_back);
        last_in = unit.pkts_in; last_out = unit.pkts_out; last_unknown = unit.unknown; last_up = unit.upload_bytes;
        next_summary_ms = now + 10000;
    }
}

/* ---- the hard-drive songs without the e-Amusement service (2026-12-21) --------
 * Main serves the flash image (slot 4, the .sav) to the core through
 * user_io_poll(); tools/build-hps-mp3.sh puts these two calls there. With npu=1
 * the game gets a copy that lists its hard-drive songs while off line; the file
 * keeps the original bytes (s573_flashpatch.h). Without npu=1, or for any other
 * title or core, nothing is touched. */
extern int s573_core_is_573(void);                          /* s573mp3.cpp */
void s573_flash_to_core(int disk, const char *name, unsigned long long ofs, uint8_t *buf, int len)
{
    static int seen;
    int n;
    if (disk != 4 || !s573_opt_npu() || !s573_core_is_573()) return;
    if (!ofs) seen = 0;
    if (!(n = s573_flashpatch_read(name, ofs, buf, len))) return;
    seen += n;
    s573_logf("s573npu: %s: hard-drive songs without the e-Amusement service -- game patch at %06llx (%d of %d; the .sav is not changed)\n",
              name, ofs, seen, s573_flashpatch_count(name));
}
void s573_flash_from_core(int disk, const char *name, unsigned long long ofs, uint8_t *buf, int len)
{
    if (disk != 4 || !s573_core_is_573()) return;           /* undone whatever npu= says now */
    s573_flashpatch_write(name, ofs, buf, len);
}
