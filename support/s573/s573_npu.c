/* s573_npu.c -- the e-Amusement Network PCB Unit's side of the slot-2 window.
 * See s573_npu.h and docs/2026-12-14-e-amusement-network-unit-research.md.
 * Released under the GNU GPL v2. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "s573_npu.h"
#include "s573_npufs.h"

#define MEM_BASE   0x80000000u
#define MEM_PAGES  4096u                 /* 16 MB of 4 KB pages */
#define ID_BASE    0x80e00000u           /* serial 8, MAC 6 at +8, drive present at +0x10 (0x8010bf40) */

/* word0 of CMD_573_NPU (rtl/s573_npu.v) */
#define W0_PRESENT  0x8000
#define W0_ATTACHED 0x4000
#define W0_REG04    0x2000
/* word1 */
#define W1_APPLY    0x8000
#define W1_ATTACH   0x4000
#define W1_MAGIC    0x2000
#define W1_FLUSHTX  0x1000
#define W1_FLUSHRX  0x0800
#define W1_ZERO     0x0400
#define W1_COMMIT   0x0200
/* word5 */
#define W5_RSTTXN   0x0010

static const char *const state_names[] = {
    "off", "reset", "handshake", "link test", "ROM", "program started", "running"
};
const char *npu_state_name(int s)
{
    return (s >= 0 && s <= NPU_APP) ? state_names[s] : "?";
}

static void note(npu_t *u, const char *fmt, const char *a, unsigned b, unsigned c)
{
    snprintf(u->note, sizeof u->note, fmt, a, b, c);
}

const char *npu_take_note(npu_t *u)
{
    static char line[sizeof u->note];
    memcpy(line, u->note, sizeof line);
    u->note[0] = 0;
    return line;
}

uint8_t npu_crc8(const uint8_t *p, int n)
{
    uint8_t crc = 0;
    int i, b;
    for (i = 0; i < n; i++) {
        uint8_t x = p[i];
        for (b = 0; b < 8; b++) {
            uint8_t mix = (uint8_t)((crc ^ x) & 1);
            crc >>= 1;
            if (mix) crc ^= 0x8c;
            x >>= 1;
        }
    }
    return crc;
}

/* ---- the unit's memory ---- */
static uint8_t *mem_at(npu_t *u, uint32_t a, int make)
{
    uint32_t pg;
    if (a < MEM_BASE || a - MEM_BASE >= MEM_PAGES * 4096u) return 0;
    pg = (a - MEM_BASE) >> 12;
    if (!u->page[pg]) {
        if (!make) return 0;
        u->page[pg] = (uint8_t *)calloc(1, 4096);
        if (!u->page[pg]) return 0;
    }
    return u->page[pg] + (a & 0xfff);
}
static void mem_write(npu_t *u, uint32_t a, const uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) { uint8_t *q = mem_at(u, a + i, 1); if (q) *q = p[i]; }
}
static uint8_t mem_read8(npu_t *u, uint32_t a)
{
    uint8_t *q = mem_at(u, a, 0);
    return q ? *q : 0;
}

/* ---- the queue of words for the game ---- */
static void q_clear(npu_t *u)
{
    u->out_len = u->out_head = u->out_committed = 0;
    u->n_ends = 0;
}
static void q_compact(npu_t *u)
{
    int k = u->out_committed, i;
    if (k == 0) return;
    memmove(u->outq, u->outq + k, (size_t)(u->out_len - k) * sizeof u->outq[0]);
    u->out_len -= k; u->out_head -= k; u->out_committed = 0;
    for (i = 0; i < u->n_ends; i++) u->ends[i] -= k;
    while (u->n_ends && u->ends[0] <= 0) { memmove(u->ends, u->ends + 1, (size_t)(--u->n_ends) * sizeof u->ends[0]); }
}
static int q_room(npu_t *u, int words)
{
    q_compact(u);
    return u->out_len + words <= NPU_OUTQ_WORDS && u->n_ends < (int)(sizeof u->ends / sizeof u->ends[0]);
}
/* one packet: header {type, 0, id, len} + payload, padded to a whole word */
static void q_packet(npu_t *u, uint8_t type, uint16_t id, const uint8_t *pl, int len)
{
    uint8_t h[6];
    int i, n = 6 + len;
    if (!q_room(u, (n + 1) / 2)) { u->unknown++; note(u, "%s: reply dropped, queue full (%u words)", "npu", (unsigned)u->out_len, 0); return; }
    h[0] = type; h[1] = 0; h[2] = (uint8_t)id; h[3] = (uint8_t)(id >> 8);
    h[4] = (uint8_t)len; h[5] = (uint8_t)(len >> 8);
    for (i = 0; i < n; i += 2) {
        uint8_t lo = i < 6 ? h[i] : pl[i - 6];
        uint8_t hi = (i + 1 < 6) ? h[i + 1] : (i + 1 < n ? pl[i + 1 - 6] : 0);
        u->outq[u->out_len++] = (uint16_t)(lo | (hi << 8));
    }
    u->ends[u->n_ends++] = u->out_len;
    u->pkts_out++;
}
static void q_raw(npu_t *u, const uint16_t *w, int n)     /* one block, committed whole */
{
    if (!q_room(u, n)) return;
    memcpy(u->outq + u->out_len, w, (size_t)n * sizeof w[0]);
    u->out_len += n;
    u->ends[u->n_ends++] = u->out_len;
}
/* how many words may go down now: never past the end of the first packet that is
 * not whole in the fabric yet, so a commit never exposes part of the next one */
static int q_avail(npu_t *u, int max)
{
    int lim = u->out_len, i;
    for (i = 0; i < u->n_ends; i++)
        if (u->ends[i] > u->out_head) { lim = u->ends[i]; break; }
    /* whole packets after it may follow if they fit entirely */
    for (; i < u->n_ends && u->ends[i] - u->out_head <= max; i++) lim = u->ends[i];
    lim -= u->out_head;
    return lim < max ? lim : max;
}
static int q_at_end(npu_t *u)
{
    int i;
    for (i = 0; i < u->n_ends; i++) if (u->ends[i] == u->out_head) return 1;
    return 0;
}

/* ---- the unit ---- */
void npu_init(npu_t *u, const uint8_t serial6[6], const uint8_t mac[6])
{
    memset(u, 0, sizeof *u);
    u->serial[0] = 0x01;                       /* DS2401 family code */
    memcpy(u->serial + 1, serial6, 6);
    u->serial[7] = npu_crc8(u->serial, 7);
    memcpy(u->mac, mac, 6);
    u->hdd_exist = 1;
    u->next_id = 0x4000;
    u->state = NPU_OFF;
}

void npu_free(npu_t *u)
{
    unsigned i;
    for (i = 0; i < MEM_PAGES; i++) { free(u->page[i]); u->page[i] = 0; }
}

void npu_set_fitted(npu_t *u, int fitted)
{
    if (fitted && u->state == NPU_OFF) {
        u->attached = 1; u->state = NPU_RESET; u->status = 0; u->magic = 0;
        u->flush_tx = u->flush_rx = u->zero_ptrs = 1;
        q_clear(u); u->in_len = 0;
        note(u, "%s: unit plugged in", "npu", 0, 0);
    } else if (!fitted && u->state != NPU_OFF) {
        u->attached = 0; u->state = NPU_OFF; u->magic = 0; u->status = 0;
        note(u, "%s: unit taken out", "npu", 0, 0);
    }
}

static void enter(npu_t *u, int s)
{
    if (u->state != s)
        snprintf(u->note, sizeof u->note, "npu: %s -> %s", npu_state_name(u->state), npu_state_name(s));
    u->state = s;
}

static void on_reset(npu_t *u)
{
    /* the fabric has already cleared the window (rtl/s573_npu.v, UNIT RESET) */
    u->resets++;
    u->status = 0; u->magic = 0; u->hs_nonzero = 0;
    q_clear(u); u->in_len = 0;
    enter(u, NPU_RESET);
}

static void link_pattern(npu_t *u)
{
    static uint16_t w[NPU_LINK_WORDS];
    int i;
    /* 0x8010ce98 checks each word against the complement of its index */
    for (i = 0; i < NPU_LINK_WORDS; i++)
#ifndef S573_NPU_MUT_LINK_PLAIN
        w[i] = (uint16_t)~i;
#else
        w[i] = (uint16_t)i;                    /* RED: the plain index */
#endif
    q_raw(u, w, NPU_LINK_WORDS);
}

static void on_ctl(npu_t *u, uint8_t x)
{
    switch (u->state) {
    case NPU_HS:
        /* 0x8010c560: 3 c f 5 a 0 must come back as c 3 0 a 5 0 */
#ifndef S573_NPU_MUT_HS_ECHO
        u->status = x ? (uint8_t)(x ^ 0xf) : 0;
#else
        u->status = x;                         /* RED: a plain echo */
#endif
        if (x) u->hs_nonzero = 1;
        else if (u->hs_nonzero) { u->magic = 1; enter(u, NPU_LINK); }
        break;
    case NPU_LINK:
        /* 0x8010c838: the unit echoes each step once it has done its part */
        if (x == 1) {                          /* the game has just reset its ring */
            u->flush_tx = u->flush_rx = u->zero_ptrs = 1;
            q_clear(u);
        } else if (x == 2) {
            link_pattern(u);
        }
        u->status = x;
        if (x == 8) enter(u, NPU_ROM);
        break;
    case NPU_APPWAIT:
        if (x == 0xf) {                        /* the game has reset its ring and started its packet layer */
            uint8_t *p;
            u->flush_tx = u->flush_rx = u->zero_ptrs = 1;
            q_clear(u); u->in_len = 0;
            /* the identity the game reads next (0x8010bf40) */
            mem_write(u, ID_BASE, u->serial, 8);
            mem_write(u, ID_BASE + 8, u->mac, 6);
            p = mem_at(u, ID_BASE + 0x10, 1); if (p) *p = u->hdd_exist;
            enter(u, NPU_APP);
#ifndef S573_NPU_MUT_NO_PING
            /* the game's link flag (0x801c7f90) counts pings from the unit
             * (handler 0x80074524); it waits for the first one */
            q_packet(u, 0x01, u->next_id++, 0, 0);
#endif
        }
        break;
    default:
        break;                                 /* reset: the game writes 0 here; others: nothing expected */
    }
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void on_packet(npu_t *u, const uint8_t *p, int len)
{
    uint8_t  type = p[0];
    uint16_t id = le16(p + 2);
    const uint8_t *pl = p + 6;
    u->pkts_in++;
    switch (type) {
    case 0x00:                                 /* the game's reply to our ping */
        u->pings_back++;
        break;
    case 0x01:                                 /* ping (unit 0x80112d28) */
        q_packet(u, 0x00, id, 0, 0);
        break;
    case 0x80:                                 /* write memory {addr, len, data} (0x80112d5c) */
        if (len >= 6) {
            uint32_t a = le32(pl), n = le16(pl + 4);
            if (n > (uint32_t)len - 6) n = (uint32_t)len - 6;
            mem_write(u, a, pl + 6, n);
            u->upload_bytes += n;
        }
        q_packet(u, 0x00, id, 0, 0);
        break;
    case 0x81: {                               /* read memory {addr, len} (0x80112dd4) */
        static uint8_t d[0x1100];
        uint32_t a = len >= 6 ? le32(pl) : 0, n = len >= 6 ? le16(pl + 4) : 0, i;
        if (n > sizeof d) n = sizeof d;
        for (i = 0; i < n; i++) d[i] = mem_read8(u, a + i);
        q_packet(u, 0x00, id, d, (int)n);
        break;
    }
    case 0x82:                                 /* run code at {addr} (0x80112e4c): reply, then start */
        u->exec_addr = len >= 4 ? le32(pl) : 0;
        q_packet(u, 0x00, id, 0, 0);
        u->status = 0xf; u->magic = 1;
        snprintf(u->note, sizeof u->note, "npu: program started at %08x (%u bytes uploaded)", (unsigned)u->exec_addr, (unsigned)u->upload_bytes);
        u->state = NPU_APPWAIT;
        break;
    case 0x83: {                               /* byte sum of {addr, len} (0x80112ed8) */
        uint32_t a = len >= 8 ? le32(pl) : 0, n = len >= 8 ? le32(pl + 4) : 0, s = 0, i;
        uint8_t r[4];
        if (n > 0x01000000u) n = 0x01000000u;
        for (i = 0; i < n; i++) s += mem_read8(u, a + i);
        r[0] = (uint8_t)s; r[1] = (uint8_t)(s >> 8); r[2] = (uint8_t)(s >> 16); r[3] = (uint8_t)(s >> 24);
        q_packet(u, 0x00, id, r, 4);
        break;
    }
    default: {                                 /* sockets 0x20-0x3a, files 0x40-0x54 */
        static const uint8_t err[4] = { 0xff, 0xff, 0xff, 0xff };
        static uint8_t rep[NPUFS_REPLY_MAX];
        if (u->fs) {
            int n = npufs_request((npufs_t *)u->fs, type, pl, len, rep);
            if (n >= 0) { q_packet(u, 0x00, id, rep, n); break; }
        }
        u->unknown++;
        if (type != u->last_unknown)
            snprintf(u->note, sizeof u->note, "npu: type %02x (%s) not served yet -- answered -1", type,
                     type >= 0x20 && type <= 0x3a ? "socket" : type >= 0x40 && type <= 0x54 ? "file" : "?");
        u->last_unknown = type;
        q_packet(u, 0x00, id, err, 4);
        break;
    }
    }
}

/* bytes from the game, in stream order (low byte of each word first) */
static void take(npu_t *u, const uint16_t *w, int n)
{
    int i, k;
    if (u->state == NPU_LINK) { u->link_in += (uint32_t)n; return; }   /* the link test's pattern */
    if (u->state == NPU_OFF || u->state == NPU_RESET || u->state == NPU_HS) return;
    for (i = 0; i < n; i++) {
        uint8_t b[2] = { (uint8_t)w[i], (uint8_t)(w[i] >> 8) };
        for (k = 0; k < 2; k++) {
            if (u->in_len < (int)sizeof u->in) u->in[u->in_len++] = b[k];
            if (u->in_len == 6) {
                int len = le16(u->in + 4);
                if (len > NPU_PKT_MAX - 6) {
                    snprintf(u->note, sizeof u->note, "npu: bad packet header (type %02x, length %d) -- resync", u->in[0], len);
                    u->in_len = 0;
                    continue;
                }
                u->in_need = 6 + ((len + 1) & ~1);
            }
            if (u->in_len >= 6 && u->in_len >= u->in_need) {
                on_packet(u, u->in, le16(u->in + 4));
                u->in_len = 0;
            }
        }
    }
}

int npu_service(npu_t *u, const npu_io_t *io)
{
    static uint16_t pop[NPU_TXN_WORDS];
    uint16_t w0, w1, w5, flags, rxfree;
    int i, P, Q, att, reg04, rsttxn;
    uint8_t ctl, cw, rc;

    io->begin(io->ctx);
    w0 = io->xfer(io->ctx, CMD_573_NPU);
    if (!(w0 & W0_PRESENT)) { io->end(io->ctx); return -1; }
    att = !!(w0 & W0_ATTACHED); reg04 = !!(w0 & W0_REG04);
    ctl = (uint8_t)((w0 >> 8) & 0xf); cw = (uint8_t)((w0 >> 4) & 0xf); rc = (uint8_t)(w0 & 0xf);
    if (!u->have_seen) { u->seen_ctl_writes = cw; u->seen_reset_count = rc; u->have_seen = 1; }

    if (u->state != NPU_OFF && att) {
        if (rc != u->seen_reset_count) {
            u->seen_reset_count = rc;
#ifdef S573_NPU_MUT_RESET_EATS_CTL
            u->seen_ctl_writes = cw;               /* RED: drops the handshake's first nibble */
#endif
            on_reset(u);
        }
        if (u->state == NPU_RESET && reg04) enter(u, NPU_HS);
        if (cw != u->seen_ctl_writes) { u->seen_ctl_writes = cw; on_ctl(u, ctl); }
    } else {
        u->seen_reset_count = rc; u->seen_ctl_writes = cw;
    }

    flags = (uint16_t)(W1_APPLY | (u->attached ? W1_ATTACH : 0) | (u->magic ? W1_MAGIC : 0) |
                       (u->flush_tx ? W1_FLUSHTX : 0) | (u->flush_rx ? W1_FLUSHRX : 0) |
                       (u->zero_ptrs ? W1_ZERO : 0) | (u->status & 0xf));
    if (u->out_head > u->out_committed && q_at_end(u)) { flags |= W1_COMMIT; u->out_committed = u->out_head; }
    u->flush_tx = u->flush_rx = u->zero_ptrs = 0;

    w1 = io->xfer(io->ctx, flags);                 /* up: words the game has sent */
    (void)io->xfer(io->ctx, 0);                    /* the game's TX pointer */
    (void)io->xfer(io->ctx, 0);                    /* the game's RX pointer */
    P = w1 & 0x1fff; if (P > NPU_TXN_WORDS) P = NPU_TXN_WORDS;
    if (!att) P = 0;
    rxfree = io->xfer(io->ctx, (uint16_t)P);
    Q = q_avail(u, NPU_TXN_WORDS - P);
    if (Q > (rxfree & 0x1fff)) Q = rxfree & 0x1fff;
    if (!att) Q = 0;
    w5 = io->xfer(io->ctx, (uint16_t)Q);
    for (i = 0; i < P; i++) pop[i] = io->xfer(io->ctx, 0);
    for (i = 0; i < Q; i++) (void)io->xfer(io->ctx, u->outq[u->out_head + i]);
    io->end(io->ctx);

    rsttxn = !!(w5 & W5_RSTTXN);
    if (rsttxn) return 0;                          /* void: the reset is handled next time */
    u->out_head += Q;
    take(u, pop, P);

    /* a reply went down whole: commit it now rather than one poll later */
    if (u->out_head > u->out_committed && q_at_end(u)) {
        io->begin(io->ctx);
        w0 = io->xfer(io->ctx, CMD_573_NPU);
        if ((w0 & 0xf) == u->seen_reset_count) {
            flags = (uint16_t)(W1_APPLY | (u->attached ? W1_ATTACH : 0) | (u->magic ? W1_MAGIC : 0) |
                               W1_COMMIT | (u->status & 0xf));
            (void)io->xfer(io->ctx, flags);
            u->out_committed = u->out_head;
        }
        io->end(io->ctx);
    }
    q_compact(u);
    return 0;
}
