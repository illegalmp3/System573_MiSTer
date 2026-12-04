/* -----------------------------------------------------------------------------
 * s573msu.cpp - SIO1's cable: the Multisession Unit side (first stage: a monitor)
 *
 * DrumMania 4th Mix and later talk to a Multisession Unit (Konami GXA25-PWB(A))
 * over SIO1, which the 573 brings out through the security cartridge's RS-232
 * "network" port (psx-spx konamisystem573.md). The fabric carries the line at the
 * byte level (rtl/s573_sio1_link.v, psx_patches/0036) to CMD_573_SIO1 (0x66).
 *
 * This first stage plugs nothing in: the cable stays unattached, exactly as a
 * cabinet with no unit, and every byte the game sends is written to the session
 * log -- raw, and split into SLIP frames (the unit's software is built from
 * slipdrv.c / dgram.c / packet.c). What the game sends at boot settles the
 * framing and the first request before the unit's side is written.
 *
 * Docs: docs/2026-12-03-multisession-unit.md.  Released under the GNU GPL v2.
 * ---------------------------------------------------------------------------- */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#ifdef S573_HOST_TEST
#include "tests/host_main_stubs.h"
#else
#include "../../spi.h"
#include "../../user_io.h"
#endif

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

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

static int      old_rtl;                   /* the fabric never answered: no SIO1 link */
static int      lines_seen = -1;           /* last DTR/RTS pair logged */
static uint32_t total_bytes, total_frames, logged_bytes, ovf_count;
static uint32_t win_bytes, win_frames;
static uint64_t next_summary_ms;

/* SLIP (RFC 1055): END 0xC0, ESC 0xDB, ESC_END 0xDC, ESC_ESC 0xDD */
static uint8_t  fr[2048];
static int      fr_len, fr_esc, fr_long;

static void hex_line(const char *what, const uint8_t *p, int n, int shown_max)
{
    char line[3 * 1024 + 128];
    int k = 0, i, show = n < shown_max ? n : shown_max;
    k += snprintf(line + k, sizeof line - k, "s573msu: %s %d:", what, n);
    for (i = 0; i < show && k < (int)sizeof line - 8; i++)
        k += snprintf(line + k, sizeof line - k, " %02x", p[i]);
    if (show < n) snprintf(line + k, sizeof line - k, " ...");
    s573_logf("%s\n", line);
}

static void frame_end(void)
{
    if (fr_len == 0 && !fr_long) return;   /* back-to-back ENDs: nothing between */
    total_frames++; win_frames++;
    if (logged_bytes < LOG_BUDGET) {
        hex_line(fr_long ? "frame(cut)" : "frame", fr, fr_len, 1024);
        logged_bytes += (uint32_t)fr_len;
    }
    fr_len = 0; fr_esc = 0; fr_long = 0;
}

static void slip_byte(uint8_t b)
{
    if (b == 0xC0) { frame_end(); return; }
    if (fr_esc) {
        fr_esc = 0;
        if (b == 0xDC) b = 0xC0;
        else if (b == 0xDD) b = 0xDB;
    } else if (b == 0xDB) {
        fr_esc = 1;
        return;
    }
    if (fr_len < (int)sizeof fr) fr[fr_len++] = b; else fr_long = 1;
}

void s573msu_poll(void)
{
    uint16_t s, w;
    uint8_t  raw[MAX_PER_POLL];
    int      n, i, got = 0;
    uint64_t now;

    if (old_rtl) return;

    s = spi_uio_cmd_cont(CMD_573_SIO1);
    if (!(s & ST_PRESENT)) {
        DisableIO();
        old_rtl = 1;
        s573_logf("s573msu: this core has no SIO1 link (CMD 0x66 unanswered) -- off\n");
        return;
    }
    n = s & ST_UP_CNT;
    if (n > MAX_PER_POLL) n = MAX_PER_POLL;
    /* word1: clear the sticky flags once they have been seen; never attach here */
    spi_w((s & (ST_UP_OVF | ST_DN_OVF)) ? 0x8002 : 0x0000);
    for (i = 0; i < n; i++) {
        w = spi_w(0x0000);
        if (!(w & 0x8000)) break;
        raw[got++] = (uint8_t)w;
    }
    DisableIO();

    if (s & ST_UP_OVF) {
        ovf_count++;
        s573_logf("s573msu: *** the fabric's SIO1 FIFO overflowed -- bytes lost ***\n");
    }
    {
        int l = (s >> 12) & 3;             /* {DTR, RTS} */
        if (l != lines_seen) {
            s573_logf("s573msu: SIO1 DTR=%d RTS=%d (unit: not attached)\n", (l >> 1) & 1, l & 1);
            lines_seen = l;
        }
    }

    if (got) {
        total_bytes += (uint32_t)got; win_bytes += (uint32_t)got;
        if (logged_bytes < LOG_BUDGET) hex_line("tx", raw, got, 1024);
        for (i = 0; i < got; i++) slip_byte(raw[i]);
    }

    now = mono_ms();
    if (now >= next_summary_ms) {
        if (win_bytes)
            s573_logf("s573msu: 10 s: %u bytes, %u SLIP frames (session %u bytes, %u frames%s)\n",
                      win_bytes, win_frames, total_bytes, total_frames,
                      logged_bytes >= LOG_BUDGET ? ", full logging stopped at 512 KB" : "");
        win_bytes = win_frames = 0;
        next_summary_ms = now + 10000;
    }
}
