/* s573_npu.h -- the e-Amusement Network PCB Unit, as GF8-11 / DM7-10 meet it.
 *
 * The unit (PWB0000100991: TX3927, Spartan-II, DP83815, IDE hard drive) sits in
 * PCMCIA slot 2. The game drives it through a small register window
 * (rtl/s573_npu.v) and, once it is up, talks to it in packets. Everything here is
 * read out of the game's own driver (GF11, GAME.DAT program at 0x80010000) and of
 * the unit's program that the game uploads (GAME.DAT 0x1dbde8, load 0x80100000);
 * docs/2026-12-14-e-amusement-network-unit-research.md has the addresses.
 *
 * Stage 1 (this file): the bring-up -- reset, the nibble handshake, the link self
 * test, the upload of the unit's program and its start, the unit's first ping, and
 * the identity reads (serial number, MAC, hard drive present).
 * Stage 2: files (0x40-0x54) and 0x37 go to the hard drive in a folder
 * (s573_npufs.c) when npu_t.fs is set. Other sockets (0x20-0x3a) are answered
 * with an error.
 *
 * Pure C, no I/O: npu_service() runs one exchange with the fabric through the
 * word callback in npu_io_t (s573npu.cpp passes SPI; the host test a model).
 * Released under the GNU GPL v2. */
#ifndef S573_NPU_H
#define S573_NPU_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define CMD_573_NPU        0x65
#define NPU_TXN_WORDS      1000     /* pops + pushes per exchange (index tops out at 1023) */
#define NPU_PKT_MAX        0x1110   /* header + the largest payload the game accepts (0x1100) */
#define NPU_OUTQ_WORDS     8192
#define NPU_LINK_WORDS     0xa00    /* the link test's 0x1400 bytes each way (0x8010ce44) */

/* the unit's state, as the game walks it (docs section 3b) */
enum {
    NPU_OFF = 0,     /* not attached */
    NPU_RESET,       /* held in reset by the game (0x04 = 0) */
    NPU_HS,          /* ROM up, the nibble handshake (0x8010c560) */
    NPU_LINK,        /* the link self test, control 1..8 (0x8010c838) */
    NPU_ROM,         /* the ROM's packet server: upload, run (0x8010c680) */
    NPU_APPWAIT,     /* the unit's program started; waiting for control 0xf */
    NPU_APP          /* the unit's program running */
};

typedef struct {
    /* what the stand-in wants in the window (word1 of every exchange) */
    int      attached, magic;
    uint8_t  status;
    int      flush_tx, flush_rx, zero_ptrs;     /* one-shot, cleared once sent */
    /* what the fabric last said */
    int      state;
    uint8_t  seen_ctl_writes, seen_reset_count;
    int      have_seen;
    int      hs_nonzero;                         /* the handshake has had a non-zero nibble */
    /* the game's byte stream to the unit (packets) */
    uint8_t  in[NPU_PKT_MAX + 2];
    int      in_len, in_need;
    /* words for the game, whole packets; committed only at packet ends */
    uint16_t outq[NPU_OUTQ_WORDS];
    int      out_len, out_head, out_committed;
    int      ends[256], n_ends;                  /* word index of each queued packet's end */
    /* the unit's memory, as far as the game writes and reads it (16 MB from
     * 0x80000000, in 4 KB pages made on first write) */
    uint8_t *page[4096];
    uint16_t next_id;
    /* identity (0x80e00000: DS2401 serial, 0x80e00008: MAC, 0x80e00010: drive present) */
    uint8_t  serial[8], mac[6], hdd_exist;
    /* counters for the log */
    uint32_t link_in, pkts_in, pkts_out, unknown, upload_bytes, resets, pings_back;
    uint32_t exec_addr;
    uint8_t  last_unknown;
    char     note[160];
    /* the hard drive (s573_npufs.h), or 0: file requests are then answered -1 */
    void    *fs;
} npu_t;

/* the fabric, one word at a time: xfer sends `dn` and returns what came up with it */
typedef struct {
    void     *ctx;
    void    (*begin)(void *ctx);                 /* EnableIO */
    uint16_t (*xfer)(void *ctx, uint16_t dn);
    void    (*end)(void *ctx);                   /* DisableIO */
} npu_io_t;

/* serial: 6 bytes of serial number (the family code 0x01 and the CRC are added) */
void npu_init(npu_t *u, const uint8_t serial6[6], const uint8_t mac[6]);
void npu_free(npu_t *u);
void npu_set_fitted(npu_t *u, int fitted);       /* plug the unit in or take it out */

/* One exchange (and a short commit exchange after it when a reply went down).
 * Returns 0, or -1 if the fabric does not answer CMD_573_NPU (older core). */
int  npu_service(npu_t *u, const npu_io_t *io);

/* for the log: a line about the last state change or odd event, or "" */
const char *npu_take_note(npu_t *u);
const char *npu_state_name(int s);

/* Dallas 1-wire CRC8 (DS2401 ROM code), for the tests */
uint8_t npu_crc8(const uint8_t *p, int n);

#ifdef __cplusplus
}
#endif
#endif
