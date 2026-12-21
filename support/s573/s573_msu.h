/* s573_msu.h -- the Multisession Unit's server, as far as one cabinet meets it.
 *
 * The unit (Konami GXA25-PWB(A)) runs GXA25PWB.EBF from its own disc. Everything
 * here is read out of that program (b05jba02, load 0x80000000) and of the game
 * (DrumMania 5th and 10th Mix, 0x80010000); docs/2026-12-03-multisession-unit.md has the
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

/* a byte queue as the unit's sockets are (0x80004810: buffer, size, end, read) */
typedef struct { uint8_t b[0x800]; int end, rd; } msu_q_t;

/* the reliable byte stream between the unit and a cabinet (ctx+0x1928;
 * init 0x800026d8, receive 0x800027a0, send 0x80002a04). TCP-like: 8-bit
 * sequence numbers, a 0x40-byte window, up to 8 segments in flight, RTO from a
 * smoothed RTT, go-back-N on a timeout, the client dropped after 10 timeouts. */
typedef struct {
    uint8_t  snd_una, snd_nxt, peer_win, rcv_nxt;   /* +0x10, +0x11, +0x12, +0x14 */
    int      ack_due;                               /* +0x18 */
    int32_t  srtt, rttvar, rto;                     /* +0x20, +0x24, +0x28 */
    int      retries;                               /* +0x2c */
    struct { uint32_t t; uint8_t end; } ring[8];    /* +0x3c */
    int      head, tail, n;                         /* +0x34, +0x30, +0x38 */
    int      dead;                                  /* the -9 callback fired */
} msu_stream_t;

typedef struct {
    /* per client (index id-1) -- GXA25PWB.EBF context, stride 0x1a1c */
    int      registered;         /* ctx+0x14 */
    uint32_t last_heard;         /* ctx+0x18 */
    uint8_t  id[32];             /* table gp+0x6870 + id*32: the 02 message's payload */
    int      reply03;            /* ctx+0x189c: a 03 is owed */
    int      reply21;            /* ctx+0x1a04: a 21 is owed */
    int      reply1f;            /* ctx+0x1a0c: a 1f is owed */
    int      reply07;            /* ctx+0x18d4: a 07 is owed */
    uint8_t  echo[0x3e]; int echo_len;
    struct { int a, b; } q04[5]; int q04_n; int q04_ovf;   /* ctx+0x18a0.. */
    uint32_t nt_pending, nt_gen; int nt_sent;              /* ctx+0x191c, +0x1920, +0x1924 */
    msu_stream_t st;
    msu_q_t  stx;                /* ctx+0x3c: what the unit has to send on the stream */
    msu_q_t  srx;                /* ctx+0x4c: what the stream delivered, for the handlers */
    /* session play, the backing track the unit plays for this cabinet
     * (ctx+0x19ac, cleared by 0x800016d0). A reply state is 0 (none owed),
     * 1 (done) or 2 (refused); the reply carries 1 for done, 0 otherwise. */
    struct {
        int      st41, st43, st45, st4b, st49, st4d;   /* +0x00 .. +0x14 */
        int      pos_due, end_due;                     /* +0x18, +0x1c */
        int      chan;                                 /* +0x20: the audio channel, 0x13 */
        int      interval, watch;                      /* +0x24 (16 ms ticks), +0x28 (client index) */
        int      playing;                              /* +0x2c */
        uint32_t pos;                                  /* +0x30: the play position reported */
        int      count, via4c;                         /* +0x34, +0x38 */
        int      ev, ev_status, last_cmd;              /* +0x3c, +0x40, +0x44 */
        int      volume;
        char     name[0x41];                           /* the 40 message's file name */
    } sp;
    int      st51, st59, st61, st63;   /* ctx+0x19f4 .. +0x1a00: the mixer (0x8000d1b0..) */
    int      st69;                     /* ctx+0x1a10 */
} msu_client_t;

typedef struct {
    msu_client_t c[MSU_CLIENTS];
    uint32_t now;                /* gp-0x7ec0: the unit's 1 ms tick (timer 0, CPRA 0x4073) */
    uint32_t gen;                /* gp+0x6f14 */
    uint32_t members;            /* gp+0x6f18 */
    uint32_t status;             /* gp-0x7fc0: the unit's self-check result, 0 = good */
    /* receive side: SLIP decoder */
    uint8_t  rx[2048]; int rx_len, rx_esc, rx_long;
    uint8_t  last_in[64]; int last_in_len;   /* the last frame taken, decoded, with header and FCS */
    /* counters for the log */
    uint32_t frames_in, frames_bad, frames_out, unknown, retransmits, timeouts;
    uint32_t session_msgs;       /* session-play requests (0x40-0x68) taken */
    uint8_t  last_unknown;
} msu_t;

void msu_init(msu_t *m);

/* the unit's clock, in ms; set it before msu_rx_byte / msu_poll */
static inline void msu_set_time(msu_t *m, uint32_t ms) { m->now = ms; }
/* The unit's clock across a core pause (2026-12-21): advance `unit_ms` by the
 * wall time since `prev_wall` unless the core was paused, and return it. A pause
 * stops the whole emulated machine, the unit with it; its 10 s silence rule must
 * not see a pause. */
uint64_t msu_clock_step(uint64_t unit_ms, uint64_t prev_wall, uint64_t wall, int paused);

/* One byte from the 573. Returns 1 when it completed a frame that the unit took
 * (good FCS, addressed to the unit); the messages in it have been handled. */
int  msu_rx_byte(msu_t *m, uint8_t b);

/* One pass of the unit's service loop for client id 1..4 (GXA25PWB.EBF
 * 0x80000bb8): every owed reply, in the unit's order, in one frame. Writes the
 * SLIP-encoded frame to out and returns its length (0: nothing to send). */
int  msu_poll(msu_t *m, int id, uint8_t *out, int out_max);

/* The unit's 16 ms tick (task 0x80000f38 posts it; 0x8000095c): drops a
 * cabinet silent for 10 s, counts down the play-position reports. Call it
 * every MSU_TICK_MS, then msu_poll for every client (the unit runs a pass
 * after every event). */
#define MSU_TICK_MS 16
void msu_tick(msu_t *m);

/* the frame layer, for the tests */
uint16_t msu_fcs16(uint16_t fcs, const uint8_t *p, size_t n);

/* a line for the log about the last thing msu_rx_byte / msu_poll did (may be "") */
const char *msu_note(void);

#ifdef __cplusplus
}
#endif
#endif
