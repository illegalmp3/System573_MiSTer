/* s573_msu.h -- the Multisession Unit's server, as far as one cabinet meets it.
 *
 * The unit (Konami GXA25-PWB(A)) runs GXA25PWB.EBF from its own disc. Everything
 * here is read out of that program (b05jba02, load 0x80000000) and of the game
 * (DrumMania 5th Mix, 0x80010000); docs/2026-12-03-multisession-unit.md has the
 * addresses. Pure C, no I/O: s573msu.cpp feeds it the bytes the 573 sends on SIO1
 * and sends the frames it returns.
 * Released under the GNU GPL v2. */
#ifndef S573_MSU_H
#define S573_MSU_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define MSU_CLIENTS   4          /* the unit's four cabinet ports, ids 1..4 */
#define MSU_FRAME_MAX 1100       /* a SLIP-encoded frame, worst case */

typedef struct {
    /* per client (index id-1) -- GXA25PWB.EBF context, stride 0x1a1c */
    int      registered;         /* ctx+0x14 */
    uint8_t  id[32];             /* table gp+0x6870 + id*32: the 02 message's payload */
    int      reply03;            /* ctx+0x189c: a 03 is owed */
    int      reply21;            /* ctx+0x1a04: a 21 is owed */
    int      reply1f;            /* ctx+0x1a0c: a 1f is owed */
    int      reply07;            /* ctx+0x18d4: a 07 is owed */
    uint8_t  echo[0x3e]; int echo_len;
    struct { int a, b; } q04[5]; int q04_n; int q04_ovf;   /* ctx+0x18a0.. */
    uint32_t nt_pending, nt_gen; int nt_sent;              /* ctx+0x191c, +0x1920, +0x1924 */
} msu_client_t;

typedef struct {
    msu_client_t c[MSU_CLIENTS];
    uint32_t gen;                /* gp+0x6f14 */
    uint32_t members;            /* gp+0x6f18 */
    uint32_t status;             /* gp-0x7fc0: the unit's self-check result, 0 = good */
    /* receive side: SLIP decoder */
    uint8_t  rx[2048]; int rx_len, rx_esc, rx_long;
    /* counters for the log */
    uint32_t frames_in, frames_bad, frames_out, unknown;
    uint8_t  last_unknown;
} msu_t;

void msu_init(msu_t *m);

/* One byte from the 573. Returns 1 when it completed a frame that the unit took
 * (good FCS, addressed to the unit); the messages in it have been handled. */
int  msu_rx_byte(msu_t *m, uint8_t b);

/* One pass of the unit's service loop for client id 1..4 (GXA25PWB.EBF
 * 0x80000bb8): every owed reply, in the unit's order, in one frame. Writes the
 * SLIP-encoded frame to out and returns its length (0: nothing to send). */
int  msu_poll(msu_t *m, int id, uint8_t *out, int out_max);

/* the frame layer, for the tests */
uint16_t msu_fcs16(uint16_t fcs, const uint8_t *p, size_t n);

/* a line for the log about the last thing msu_rx_byte / msu_poll did (may be "") */
const char *msu_note(void);

#ifdef __cplusplus
}
#endif
#endif
