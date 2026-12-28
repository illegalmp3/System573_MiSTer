/* -----------------------------------------------------------------------------
 * s573msu.cpp - the Multisession Unit at the other end of SIO1's cable
 *
 * DrumMania 4th Mix and later talk to a Multisession Unit (Konami GXA25-PWB(A))
 * over SIO1, which the 573 brings out through the security cartridge's RS-232
 * "network" port (psx-spx konamisystem573.md). The fabric carries the line at the
 * byte level (rtl/s573_sio1_link.v, psx_patches/0036) to CMD_573_SIO1 (0x66).
 *
 * The unit's server is s573_msu.c, read out of the unit's own program. This file
 * plugs it in: for the titles whose MAME machine has the unit (k573msu in the
 * drmn4m / drmn9m / drmn10m machine configs) the cable is attached and every byte
 * the game sends goes to the server; whatever the server owes goes back down.
 * For every other title the cable stays unplugged and this is only a line
 * monitor, as in stage 1.
 *
 * The session log gets every frame each way, decoded, for the first 512 KB --
 * a run of identical frames as one line and a count -- then a summary every
 * 10 s; and every message the server does not answer (each new one once).
 *
 * Docs: docs/2026-12-03-multisession-unit.md.  Released under the GNU GPL v2.
 * ---------------------------------------------------------------------------- */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include "../../spi.h"
#include "../../user_io.h"
#include "../../menu.h"      /* GetIdx_S: the CD image Main mounted */

#include "s573_msu.h"

extern void s573_logf(const char *fmt, ...);

#define CMD_573_SIO1   0x66
#define ST_PRESENT     0x8000
#define ST_ATTACHED    0x4000
#define ST_DTR         0x2000
#define ST_RTS         0x1000
#define ST_UP_OVF      0x0800
#define ST_DN_OVF      0x0400
#define ST_UP_CNT      0x03ff

#define MAX_PER_POLL   512                 /* words; ~44 ms of line at 115200 Bd */
#define LOG_BUDGET     (512u * 1024u)      /* bytes of traffic logged in full per session */

/* MAME ksys573.cpp: KONAMI_573_MULTI_SESSION_UNIT in drmn4m / drmn9m / drmn10m.
 * Every set of those machine configs whose program (GAME.DAT) has the boot screen
 * "Multisession unit check": all the DrumMania ones and pcnfrk4m, 5m, 6m and 10m.
 * pcnfrk4mk, 5mk, 7m, 8m and 9m have no such screen and get no unit; 4mk, 7m and 8m play
 * like that (docs/2026-12-03-multisession-unit.md section 5). pcnfrk5m, 5mk, 6m, 9m and
 * 10m are not yet run on hardware (2026-12-28). */
static const char *const unit_titles[] = {
    "drmn4m", "drmn5m", "drmn6m", "drmn7m", "drmn7ma", "drmn8m",
    "drmn9m", "drmn9ma", "drmn10m", "pcnfrk4m",
    "pcnfrk5m", "pcnfrk6m", "pcnfrk10m",
    "d09jca02", "drmn9m_eamuse", "drmn9ma_eamuse",      /* the e-Amusement data discs, by */
    "d40jca02", "drmn10m_eamuse",                       /* MAME's name or the launcher's */
    0
};

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

static int      old_rtl;                   /* the fabric never answered: no SIO1 link */
static int      decided;                   /* the title has been looked at */
static char     cd_seen[1024];             /* the CD path it was decided for */
static uint8_t  carry[MAX_PER_POLL];       /* bytes from the 573 that came up while we sent */
static int      carry_n;
static int      fitted;                    /* this title's cabinet has a unit */
static int      lines_seen = -1;
static uint32_t total_bytes, logged_bytes, win_bytes, win_frames_in, win_frames_out;
static uint64_t next_summary_ms, decide_after_ms, next_tick_ms;
static msu_t    unit;

/* a run of identical frames is one line: "(x N)" when the run ends */
typedef struct { uint8_t f[MSU_FRAME_MAX]; int n; uint32_t rep; } run_t;
static run_t run_in, run_out;
static char last_note[512];

static void hex_line(const char *what, const uint8_t *p, int n);

static void frame_line(run_t *r, const char *what, const uint8_t *p, int n)
{
    if (n == r->n && !memcmp(p, r->f, (size_t)n)) { r->rep++; return; }
    if (r->rep) { s573_logf("s573msu: %s (the frame before x %u more)\n", what, r->rep); r->rep = 0; }
    if (n > (int)sizeof r->f) n = (int)sizeof r->f;
    memcpy(r->f, p, (size_t)n); r->n = n;
    hex_line(what, p, n);
}

static void hex_line(const char *what, const uint8_t *p, int n)
{
    char line[3 * 1100 + 64];
    int k, i;
    if (logged_bytes >= LOG_BUDGET) return;
    k = snprintf(line, sizeof line, "s573msu: %s %d:", what, n);
    for (i = 0; i < n && k < (int)sizeof line - 8; i++) k += snprintf(line + k, sizeof line - k, " %02x", p[i]);
    s573_logf("%s\n", line);
    logged_bytes += (uint32_t)n;
}

extern const char *s573_resolve_cd_set(const char *cd);   /* s573resolve.cpp */

static void decide(void)
{
    const char *cd = GetIdx_S(1), *b, *e;
    char stem[64];
    size_t n;
    int i;
    decided = 1;
    fitted = 0;
    if (!cd || !*cd) { s573_logf("s573msu: no CD mounted -- no unit\n"); return; }
    b = strrchr(cd, '/'); b = b ? b + 1 : cd;
    /* a disc found in the MAME romset folder is named for the disc (a25jaa02.chd),
     * not the set: then the launcher's set, from the resolver (s573resolve.cpp) */
    if (s573_resolve_cd_set(cd)) b = s573_resolve_cd_set(cd);
    e = strrchr(b, '.'); n = e ? (size_t)(e - b) : strlen(b);
    if (n >= sizeof stem) n = sizeof stem - 1;
    memcpy(stem, b, n); stem[n] = 0;
    for (i = 0; unit_titles[i]; i++) if (!strcmp(stem, unit_titles[i])) fitted = 1;
    s573_logf("s573msu: %s: %s\n", stem, fitted ? "Multisession Unit fitted (cable attached)" : "no unit (line monitor only)");
}

/* The unit's clock. The real unit is a box of its own, but a pause stops the
 * whole emulated machine: while the core is paused (CMD_573_SIO1 word 1 bit 15,
 * s573_sio1_link `paused`) the unit's time stands still too. Otherwise its
 * "cabinet silent for 10 s -- dropped" rule (0x800009b8) fires during any pause
 * over 10 s and the game, resumed, gets "Network error (3/--/--)" (DM10, session
 * 92, 2026-12-21: a 9-minute OSD pause on the Select Music screen). */
static uint64_t unit_ms = 0, unit_wall_prev = 0, paused_since = 0;
static int      core_paused = 0;

void s573msu_poll(void)
{
    uint16_t s, w;
    uint8_t  raw[MAX_PER_POLL];
    static uint8_t down[3 * 2048];
    int      n, i, got = 0, nd = 0, id;
    uint64_t wall = mono_ms(), now;

    unit_ms = msu_clock_step(unit_ms, unit_wall_prev, wall, core_paused);
    unit_wall_prev = wall;
    now = unit_ms;                            /* the unit's time, below */

    if (old_rtl) return;

    /* which title: once Main has mounted the CD (or after 10 s for a flash-only
     * one), and again whenever a launcher mounts another (Main keeps running
     * across core loads, so this state would otherwise carry over) */
    {
        const char *cd = GetIdx_S(1);
        if (!cd) cd = "";
        if (decided && strcmp(cd, cd_seen) != 0) { decided = 0; decide_after_ms = 0; }
        if (!decided) {
            if (!decide_after_ms) decide_after_ms = wall + 10000;
            if (*cd || wall >= decide_after_ms) {
                snprintf(cd_seen, sizeof cd_seen, "%s", cd);
                decide();
                msu_init(&unit);
                msu_set_time(&unit, (uint32_t)now);
                next_tick_ms = now + MSU_TICK_MS;
                carry_n = 0;
            }
        }
    }

    s = spi_uio_cmd_cont(CMD_573_SIO1);
    if (!(s & ST_PRESENT)) {
        DisableIO();
        old_rtl = 1;
        s573_logf("s573msu: this core has no SIO1 link (CMD 0x66 unanswered) -- off\n");
        return;
    }
    n = s & ST_UP_CNT;
    if (n > MAX_PER_POLL) n = MAX_PER_POLL;
    /* word1: plug the cable in (or keep it in) for a unit title; clear seen flags */
    {
        uint16_t w1 = 0;
        int want = decided && fitted;
        if (want != !!(s & ST_ATTACHED) || (s & (ST_UP_OVF | ST_DN_OVF)))
            w1 = (uint16_t)(0x8000 | ((s & (ST_UP_OVF | ST_DN_OVF)) ? 2 : 0) | (want ? 1 : 0));
        {
            uint16_t r1 = spi_w(w1);
            int p = (r1 >> 15) & 1;            /* 0 on a core without the bit: as before */
            if (p && !core_paused) paused_since = wall;
            if (!p && core_paused && decided && fitted)
                s573_logf("s573msu: core paused for %.1f s -- the unit's clock stood still\n",
                          (double)(wall - paused_since) / 1000.0);
            core_paused = p;
        }
        {
            static int said = -1;              /* the core holds reset for a while: say it once */
            int is = !!(s & ST_ATTACHED);
            if (want && is != said) s573_logf("s573msu: cable %s\n", is ? "attached" : "being attached");
            said = is;
        }
    }
    memcpy(raw, carry, (size_t)carry_n);      /* what came up during the last send first */
    got = carry_n; carry_n = 0;
    for (i = 0; i < n && got < MAX_PER_POLL; i++) {
        w = spi_w(0x0000);
        if (!(w & 0x8000)) break;
        raw[got++] = (uint8_t)w;
    }
    DisableIO();

    if (s & ST_UP_OVF) s573_logf("s573msu: *** the fabric's SIO1 FIFO overflowed -- bytes lost ***\n");
    if (s & ST_DN_OVF) s573_logf("s573msu: *** the fabric's down FIFO overflowed -- bytes lost ***\n");
    {
        int l = (s >> 12) & 3;
        if (l != lines_seen) {
            s573_logf("s573msu: SIO1 DTR=%d RTS=%d\n", (l >> 1) & 1, l & 1);
            lines_seen = l;
        }
    }

    if (got) {
        total_bytes += (uint32_t)got; win_bytes += (uint32_t)got;
        msu_set_time(&unit, (uint32_t)now);
        for (i = 0; i < got; i++) {
            int took = msu_rx_byte(&unit, raw[i]);
            const char *nt = msu_note();
            if (took) { win_frames_in++; frame_line(&run_in, "573->", unit.last_in, unit.last_in_len); }
            if (nt[0] && strcmp(nt, last_note)) { s573_logf("s573msu: %s\n", nt); snprintf(last_note, sizeof last_note, "%s", nt); }
        }
    }

    /* the unit's service loop: its 16 ms tick when due (GXA25PWB.EBF task
     * 0x80000f38; a late poll runs the ticks it missed, at most 8), then a pass
     * for each of its four ports; only port 0 (client 1) has a cabinet, the
     * others' frames go nowhere */
    if (decided && fitted && (s & ST_ATTACHED)) {
        msu_set_time(&unit, (uint32_t)now);
        if (now >= next_tick_ms) {
            int k = 0;
            if (now - next_tick_ms > 8 * MSU_TICK_MS) next_tick_ms = now - 8 * MSU_TICK_MS;
            while (now >= next_tick_ms && k++ < 8) {
                const char *nt;
                msu_tick(&unit);
                nt = msu_note();
                if (nt[0] && strcmp(nt, last_note)) { s573_logf("s573msu: %s\n", nt); snprintf(last_note, sizeof last_note, "%s", nt); }
                next_tick_ms += MSU_TICK_MS;
            }
        }
        for (id = 1; id <= MSU_CLIENTS; id++) {
            int k = msu_poll(&unit, id, id == 1 ? down : raw, id == 1 ? (int)sizeof down : (int)sizeof raw);
            const char *nt = msu_note();
            if (id == 1) nd = k;
            if (nt[0] && strcmp(nt, last_note)) { s573_logf("s573msu: %s\n", nt); snprintf(last_note, sizeof last_note, "%s", nt); }
        }
        if (nd) {
            win_frames_out++;
            frame_line(&run_out, "unit->", down, nd);
            spi_uio_cmd_cont(CMD_573_SIO1);
            spi_w(0x0000);
            /* every word of the command also pops a byte the 573 sent: keep those */
            for (i = 0; i < nd; i++) {
                w = spi_w((uint16_t)(0x8000 | down[i]));
                if ((w & 0x8000) && carry_n < MAX_PER_POLL) carry[carry_n++] = (uint8_t)w;
            }
            DisableIO();
        }
    }

    if (wall >= next_summary_ms) {
        if (win_bytes || win_frames_out)
            s573_logf("s573msu: 10 s: %u bytes from the 573 (%u frames to the unit), %u frames back; "
                      "session %u bytes, %u bad frames, %u session-play requests answered, "
                      "%u unanswered (last type %02x), %u resends, %u stream timeouts%s\n",
                      win_bytes, win_frames_in, win_frames_out, total_bytes, unit.frames_bad,
                      unit.session_msgs, unit.unknown, unit.last_unknown, unit.retransmits, unit.timeouts,
                      logged_bytes >= LOG_BUDGET ? "; full logging stopped at 512 KB" : "");
        win_bytes = win_frames_in = win_frames_out = 0;
        next_summary_ms = wall + 10000;
    }
}
