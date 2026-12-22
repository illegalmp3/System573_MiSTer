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
 * It is plugged in only for the four games with songs on the unit's hard drive, and
 * only when the launch needs it (s573_eamuse.h): the launcher loads the game's
 * e-Amusement data disc, or songs are already installed. In every other launch the
 * slot is empty. The drive is a folder beside the title's files,
 * games/System573/<title>.hdd/ (s573_npufs.c). Every file request is logged
 * (`s573npu: fs ...`). Requests to the network are answered with an error: the
 * service is gone.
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
#include "../../file_io.h"   /* getFullPath, HomeDir */

#include "s573_npu.h"
#include "s573_npufs.h"
#include "s573_flashpatch.h"
#include "s573_eamuse.h"

extern void s573_logf(const char *fmt, ...);
extern int  s573_opt_npu(void);                            /* s573mp3.cpp: npu=, or S573_NPU_AUTO */
extern const char *s573_resolve_cd_set(const char *cd);    /* s573resolve.cpp */

extern int s573_resolve_launch_data(void);                 /* s573resolve.cpp: the launcher names a data disc */

/* <games folder>/<drive>.hdd: the folder the launcher's own files are in */
static const char *drive_root(const char *title, char *out, size_t n)
{
    snprintf(out, n, "%s/%s.hdd", getFullPath(HomeDir()), title);
    return out;
}

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

static npu_t    unit;
static npufs_t  drive;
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
    const char *cd = GetIdx_S(1), *set, *title;
    char root[400];
    int data, songs, opt = s573_opt_npu();
    decided = 1;
    fitted = 0;
    unit.fs = 0;
    if (!cd || !*cd) return;
    set = s573_resolve_cd_set(cd);                          /* a disc found by its SHA1 may have any name */
    if (!(title = s573_eamuse_drive(set ? set : cd))) return;
    data = s573_eamuse_is_data_disc(cd) || (set && s573_resolve_launch_data());
    drive_root(title, root, sizeof root);
    songs = s573_eamuse_has_songs(root);
    fitted = s573_eamuse_fit(opt, data, songs);
    s573_logf("s573npu: %s: e-Amusement network unit %s (%s; %s%s)\n", title,
              fitted ? "plugged into PCMCIA slot 2" : "not plugged in",
              data ? "e-Amusement data disc" : "game disc", songs ? "songs on the drive" : "no songs on the drive",
              opt == S573_NPU_AUTO ? "" : opt ? "; npu=1" : "; npu=0");
    if (!fitted) return;
    npufs_close_all(&drive);
    npufs_init(&drive, root, "/tmp/s573npu-ram");          /* the unit's RAM disk: formatted at every start */
    drive.verbose = 1;
    unit.fs = &drive;
    s573_logf("s573npu: hard drive: %s\n", root);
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
 * user_io_poll(); tools/build-hps-mp3.sh puts these two calls there. In a launch the
 * unit is plugged in for, the game gets a copy that lists its hard-drive songs while
 * off line; the file keeps the original bytes (s573_flashpatch.h). Any other launch,
 * title or core gets the file as it is. The flash may be served before the CD is mounted,
 * so this asks by the save's name and by what the launcher is going to load. */
extern int s573_core_is_573(void);                          /* s573mp3.cpp */
void s573_flash_to_core(int disk, const char *name, unsigned long long ofs, uint8_t *buf, int len)
{
    static char asked[64];
    static int  on, seen;
    char root[400];
    const char *title;
    int n;
    if (disk != 4 || !s573_core_is_573()) return;
    if (!ofs || strncmp(asked, name, sizeof asked - 1)) {   /* a new pass over the file */
        snprintf(asked, sizeof asked, "%s", name);
        seen = 0;
        title = s573_eamuse_drive(name);
        on = title && s573_eamuse_fit(s573_opt_npu(), s573_resolve_launch_data(),
                                      s573_eamuse_has_songs(drive_root(title, root, sizeof root)));
    }
    if (!on || !(n = s573_flashpatch_read(name, ofs, buf, len))) return;
    seen += n;
    s573_logf("s573npu: %s: hard-drive songs without the e-Amusement service -- game patch at %06llx (%d of %d; the .sav is not changed)\n",
              name, ofs, seen, s573_flashpatch_count(name));
}
void s573_flash_from_core(int disk, const char *name, unsigned long long ofs, uint8_t *buf, int len)
{
    if (disk != 4 || !s573_core_is_573()) return;           /* undone whether or not the unit is in now */
    s573_flashpatch_write(name, ofs, buf, len);
}
