/* test_s573_npu.c -- the e-Amusement unit stand-in (s573_npu.c) against
 *   * a model of the slot-2 window (rtl/s573_npu.v, word for word: the same
 *     registers, FIFOs, pointer commit and unit-reset rules tb_s573_npu checks), and
 *   * the game's own driver, ported from the GF11 program (addresses in the
 *     comments; docs/2026-12-14-e-amusement-network-unit-research.md, 3 and 3b):
 *     board ID, reset, nibble handshake, link self test, upload + run, the wait for
 *     the unit's first ping, the identity reads, a ping and a socket call.
 * The HPS side is polled between the game's steps -- every wait, and at random
 * between register accesses (several seeds).
 * Mutations (make npu): S573_NPU_MUT_HS_ECHO, S573_NPU_MUT_LINK_PLAIN,
 * S573_NPU_MUT_NO_PING must each turn this RED. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include "../s573_npu.h"
#include "../s573_npufs.h"

static int fails;
#define CHECK(c, ...) do { if (c) { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } \
                           else { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* ======================= the window (rtl/s573_npu.v) ======================= */
#define FQ 4096
typedef struct {
    int attached, magic, reg04, rst_in_txn;
    uint8_t ctl, status, cw, rc;
    uint16_t scratch, g_tx, g_rx, u_tx, u_rx;
    int wr_rem, rd_rem, staged;
    uint16_t txf[FQ]; unsigned tx_r, tx_w;
    uint16_t rxf[FQ]; unsigned rx_r, rx_w;
    int idx, pops, pushes;
} fab_t;
static fab_t F;
static FILE *TR;                 /* NPU_TRACE=file: every access, for tb_s573_npu_replay (RTL = this model) */
static unsigned txcnt(void) { return F.tx_w - F.tx_r; }
static unsigned rxcnt(void) { return F.rx_w - F.rx_r; }

static void fab_wr_(int off, uint16_t v);
static void fab_wr(int off, uint16_t v)
{
    if (TR) fprintf(TR, "W %02x %04x\n", off, v);
    fab_wr_(off, v);
}
static void fab_wr_(int off, uint16_t v)
{
    if (!F.attached) return;
    switch (off) {
    case 0x00: F.ctl = v & 0xf; F.cw = (F.cw + 1) & 0xf; break;
    case 0x04:
        F.reg04 = v & 1;
        if (!(v & 1)) {                       /* UNIT RESET */
            F.status = 0; F.magic = 0; F.u_tx = F.u_rx = 0; F.staged = 0;
            F.tx_r = F.tx_w = F.rx_r = F.rx_w = 0; F.wr_rem = F.rd_rem = 0;
            F.rc = (F.rc + 1) & 0xf; F.rst_in_txn = 1;
        }
        break;
    case 0x20:
        if (txcnt() < 4095) F.txf[F.tx_w++ % FQ] = v;
        if (F.wr_rem) F.wr_rem--;
        break;
    case 0x30: if (v & 0x8000) F.rd_rem = v & 0x7fff; else F.wr_rem = v & 0x7fff; break;
    case 0x34: F.g_tx = v; break;
    case 0x36: F.g_rx = v; break;
    case 0x3c: F.scratch = v; break;
    }
}
static uint16_t fab_rd_(int off);
static uint16_t fab_rd(int off)
{
    uint16_t v = fab_rd_(off);
    if (TR) fprintf(TR, "R %02x %04x\n", off, v);
    return v;
}
static uint16_t fab_rd_(int off)
{
    if (!F.attached) return 0xffff;
    switch (off) {
    case 0x02: return F.status;
    case 0x06: return 0x0005;
    case 0x20: {
        uint16_t v = 0;
        if (rxcnt()) v = F.rxf[F.rx_r++ % FQ];
        if (F.rd_rem) F.rd_rem--;
        return v;
    }
    case 0x24: return (uint16_t)(txcnt() >= 4095 ? 0 : 4095 - txcnt());
    case 0x26: return (uint16_t)rxcnt();
    case 0x30: return (uint16_t)F.wr_rem;
    case 0x32: return (uint16_t)F.rd_rem;
    case 0x34: return F.u_tx;
    case 0x36: return F.u_rx;
    case 0x3a: return F.magic ? 0x5963 : 0;
    case 0x3c: return F.scratch;
    }
    return 0;
}
static uint16_t fab_word_(uint16_t din);
static uint16_t fab_word(uint16_t din)
{
    int k = F.idx;
    uint16_t v = fab_word_(din);
    if (TR) fprintf(TR, "X %03x %04x %04x\n", k, din, v);
    return v;
}
static uint16_t fab_word_(uint16_t din)
{
    int k = F.idx++;
    uint16_t up = 0;
    if (k == 0) {
        F.rst_in_txn = 0; F.pops = F.pushes = 0;
        return (uint16_t)(0x8000 | F.attached << 14 | F.reg04 << 13 | F.magic << 12 | F.ctl << 8 | F.cw << 4 | F.rc);
    }
    if (k == 1) {
        up = (uint16_t)txcnt();
        if ((din & 0x8000) && !F.rst_in_txn) {
            F.attached = !!(din & 0x4000); F.magic = !!(din & 0x2000); F.status = din & 0xf;
            if (din & 0x1000) F.tx_r = F.tx_w = 0;
            if (din & 0x0800) { F.rx_r = F.rx_w = 0; F.staged = 0; }
            if (din & 0x0200) { F.u_tx = (uint16_t)(F.u_tx + 2 * F.staged); F.staged = 0; }
            if (din & 0x0400) { F.u_tx = F.u_rx = 0; F.staged = 0; }
            if (!F.attached) F.wr_rem = F.rd_rem = 0;
        }
        return up;
    }
    if (k == 2) return F.g_tx;
    if (k == 3) return F.g_rx;
    if (k == 4) { F.pops = din & 0x3ff; return (uint16_t)(rxcnt() >= 4095 ? 0 : 4095 - rxcnt()); }
    if (k == 5) { F.pushes = din & 0x3ff; return (uint16_t)(F.rst_in_txn << 4); }
    k -= 6;
    if (k < F.pops) {
        if (!F.rst_in_txn && txcnt()) { up = F.txf[F.tx_r++ % FQ]; F.u_rx = (uint16_t)(F.u_rx + 2); }
        return up;
    }
    if (k - F.pops < F.pushes && !F.rst_in_txn && rxcnt() < 4095) { F.rxf[F.rx_w++ % FQ] = din; F.staged++; }
    return 0;
}
static void io_begin(void *c) { (void)c; F.idx = 0; }
static uint16_t io_xfer(void *c, uint16_t d) { (void)c; return fab_word(d); }
static void io_end(void *c) { (void)c; }
static const npu_io_t IO = { 0, io_begin, io_xfer, io_end };

/* ======================= the HPS side ======================= */
static npu_t U;
static unsigned rnd_state = 1, pump_odds = 0;   /* 1 in pump_odds register accesses polls the HPS */
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 16) & 0x7fff; }
static void pump(void)
{
    const char *n;
    npu_service(&U, &IO);
    n = npu_take_note(&U);
    if (*n && getenv("NPU_VERBOSE")) printf("    [%s]\n", n);
}
static void maybe_pump(void) { if (pump_odds && rnd() % pump_odds == 0) pump(); }
static void G_wr(int off, uint16_t v) { maybe_pump(); fab_wr(off, v); }
static uint16_t G_rd(int off) { maybe_pump(); return fab_rd(off); }

/* ======================= the game (GF11 driver) ======================= */
#define TICK_POLLS 4                 /* HPS polls per game "tick" of waiting */
typedef struct { uint16_t tx, rx; int avail, credit; int link_flag; uint16_t next_id; } gring_t;
static gring_t R;

static void ring_reset(void)               /* 0x80074eec */
{
    G_wr(0x34, 0); G_wr(0x36, 0);
    R.tx = R.rx = 0; R.credit = 0x10000; R.avail = 0;
}
static void upd_avail(void) { R.avail = (uint16_t)(G_rd(0x34) - R.rx) & 0xfffe; }              /* 0x80074f40 */
static void upd_credit(void) { R.credit = (uint16_t)~(uint16_t)(R.tx - G_rd(0x36)) & 0xfffe; } /* 0x80074f9c */

static int write_bytes(const uint8_t *b, int n)                  /* 0x80074ae8 / 0x80074cbc */
{
    int words, done = 0, idle = 0;
    n = (n + 1) & ~1; words = n / 2;
    if (G_rd(0x3a) != 0x5963) return -5;
    if (R.credit < n) return -0xc;
    G_wr(0x30, (uint16_t)(words & 0x7fff));
    while (done < words) {
        int fr = G_rd(0x24), k;
        if (fr > words - done) fr = words - done;
        for (k = 0; k < fr; k++, done++) G_wr(0x20, (uint16_t)(b[2 * done] | b[2 * done + 1] << 8));
        if (!fr) { pump(); if (++idle > 3 * TICK_POLLS) return -5; }
    }
    idle = 0;
    while (G_rd(0x30)) { pump(); if (++idle > 3 * TICK_POLLS) return -5; }
    R.credit -= n; R.tx = (uint16_t)(R.tx + n);
    return n;
}
static int read_bytes(uint8_t *b, int n)                         /* 0x800746fc */
{
    int words, done = 0, idle = 0;
    n = (n + 1) & ~1; words = n / 2;
    if (G_rd(0x3a) != 0x5963) return -5;
    if (R.avail < n) return -0xd;
    G_wr(0x30, (uint16_t)(0x8000 | words));
    while (done < words) {
        int a = G_rd(0x26), k;
        if (a > words - done) a = words - done;
        for (k = 0; k < a; k++, done++) { uint16_t w = G_rd(0x20); b[2 * done] = (uint8_t)w; b[2 * done + 1] = (uint8_t)(w >> 8); }
        if (!a) { pump(); if (++idle > 3 * TICK_POLLS) return -5; }
    }
    idle = 0;
    while (G_rd(0x32)) { pump(); if (++idle > 3 * TICK_POLLS) return -5; }
    R.rx = (uint16_t)(R.rx + n); R.avail -= n;
    return n;
}

/* packets (0x80074240 send, 0x80074388 receive, handlers 0x8007449c / 0x80074524) */
typedef struct { int got; uint16_t id; int len; uint8_t d[0x1100]; } reply_t;
static reply_t RP;
static int link_err;
static int send_pkt(uint8_t type, uint16_t id, const uint8_t *pl, int len)
{
    static uint8_t b[0x1110];
    int r;
    b[0] = type; b[1] = 0; b[2] = (uint8_t)id; b[3] = (uint8_t)(id >> 8); b[4] = (uint8_t)len; b[5] = (uint8_t)(len >> 8);
    if (len) memcpy(b + 6, pl, (size_t)len);
    if (len & 1) b[6 + len] = 0;
    upd_credit();
    r = write_bytes(b, 6 + len);
    G_wr(0x34, R.tx);                                           /* 0x80074fe0 */
    return r;
}
static int recv_pkt(void)
{
    uint8_t h[6];
    static uint8_t pl[0x1100];
    int len;
    upd_avail();
    if (!R.avail) return 0;
    if (read_bytes(h, 6) < 0) { link_err = -0x66; return -1; }
    len = h[4] | h[5] << 8;
    if (len > 0x1100) { link_err = -0x66; return -1; }
    if (len && read_bytes(pl, len) < 0) { link_err = -0x67; return -1; }
    G_wr(0x36, R.rx);                                           /* 0x80074f74 */
    if (h[0] == 0) {
        RP.got = 1; RP.id = (uint16_t)(h[2] | h[3] << 8); RP.len = len; memcpy(RP.d, pl, (size_t)len);
    } else if (h[0] == 1) {                                     /* a ping from the unit: echo it as type 0 */
        R.link_flag++;
        send_pkt(0, (uint16_t)(h[2] | h[3] << 8), pl, len);
    }
    return 1;
}
static int rpc(uint8_t type, const uint8_t *pl, int len, reply_t *out)
{
    uint16_t id = R.next_id++;
    int t;
    if (send_pkt(type, id, pl, len) < 0) return -1;
    RP.got = 0;
    for (t = 0; t < 0x3d * TICK_POLLS; t++) {                  /* 0x80073e0c: 0x3d ticks */
        pump();
        while (recv_pkt() > 0) if (RP.got && RP.id == id) { *out = RP; return 0; }
        if (link_err) return -1;
    }
    return -2;
}

static int wait_status(int want, int ticks)
{
    int t;
    for (t = 0; t < ticks * TICK_POLLS; t++) {
        if ((G_rd(0x02) & 0xf) == want) return 0;
        pump();
    }
    return -1;
}

static const uint16_t SCR[11] = { 0xffff, 0xff00, 0x00ff, 0xf0f0, 0x0f0f, 0xcccc, 0x3333, 0xaaaa, 0x5555, 0x1248, 0x0000 };

/* the upload image: records {u32 addr, u32 size} BE + data, then {entry, 0} */
static uint8_t IMG[64 * 1024]; static int img_len;
static uint32_t img_sum;
static void make_image(void)
{
    uint32_t recs[2][2] = { { 0x80100000u, 20000 }, { 0x80180000u, 5001 } };
    int r, i, p = 0;
    img_sum = 0;
    for (r = 0; r < 2; r++) {
        for (i = 0; i < 4; i++) IMG[p++] = (uint8_t)(recs[r][0] >> (24 - 8 * i));
        for (i = 0; i < 4; i++) IMG[p++] = (uint8_t)(recs[r][1] >> (24 - 8 * i));
        for (i = 0; i < (int)recs[r][1]; i++) { IMG[p] = (uint8_t)(rnd() ^ i); if (r == 0) img_sum += IMG[p]; p++; }
    }
    for (i = 0; i < 4; i++) IMG[p++] = (uint8_t)(0x80100000u >> (24 - 8 * i));
    for (i = 0; i < 4; i++) IMG[p++] = 0;
    img_len = p;
}

static int bring_up(const char **why)
{
    int i, s0, s2, s3, t;
    reply_t r;
    memset(&R, 0, sizeof R); R.next_id = 0x100; link_err = 0;
    /* 1. board ID (0x8010c2f4) */
    if ((G_rd(0x06) & 0xf) != 5) { *why = "board ID"; return -1; }
    /* 2. reset (0x8010c32c..0x8010c378) */
    G_wr(0x04, 0); G_wr(0x00, 0); G_wr(0x04, 1);
    if ((G_rd(0x02) & 0xf) != 0) { *why = "status 0 after reset"; return -1; }
    /* 3. nibble handshake (0x8010c560) */
    {
        static const uint8_t out[6] = { 3, 0xc, 0xf, 5, 0xa, 0 }, in[6] = { 0xc, 3, 0, 0xa, 5, 0 };
        for (i = 0; i < 6; i++) {
            G_wr(0x00, out[i]);
            if (wait_status(in[i], 0x12c)) { *why = "handshake"; return -1; }
        }
    }
    /* 4. magic (0x8010c3fc) */
    for (t = 0; G_rd(0x3a) != 0x5963; t++) { pump(); if (t > 0x2a31) { *why = "magic"; return -1; } }
    /* 5. link self test (0x8010c838) */
    s0 = s2 = s3 = 0;
    for (t = 0; ; t++) {
        int st = G_rd(0x02) & 0xf;
        if (t > 0x12d * TICK_POLLS * 8) { *why = "link test timeout"; return -1; }
        if (st >= 9) { *why = "link test status"; return -1; }
        if (st == 8) break;
        if (st != s3) { pump(); continue; }
        if (s2 == 0) {                                          /* 0x8010cdc8 + ring reset */
            for (i = 0; i < 11; i++) { G_wr(0x3c, SCR[i]); if (G_rd(0x3c) != SCR[i]) { *why = "scratch"; return -1; } }
            ring_reset(); s0 = 1;
        } else if (s2 == 1) {                                   /* 0x8010ce44 */
            static uint8_t b[0x1400];
            for (i = 0; i < 0xa00; i++) { b[2 * i] = (uint8_t)i; b[2 * i + 1] = (uint8_t)(i >> 8); }
            upd_credit();
            if (write_bytes(b, 0x1400) < 0) { *why = "link test send"; return -1; }
            G_wr(0x34, R.tx);
            s0 = 2;
        } else if (s2 == 2) {                                   /* 0x8010ce98 */
            static uint8_t b[0x2000];
            int n = 0, k;
            for (k = 0; k < 0x3d * TICK_POLLS && !n; k++) { pump(); upd_avail(); n = R.avail; }
            if (!n) { *why = "link test: nothing back"; return -1; }
            if (read_bytes(b, n) < 0) { *why = "link test read"; return -1; }
            G_wr(0x36, R.rx);
            for (k = 0; k < n / 2; k++) if ((uint16_t)~(b[2 * k] | b[2 * k + 1] << 8) != k) { *why = "link test pattern"; return -1; }
            s0 = 3;
        } else if (s2 == 3) {
            s0 = 4;                                             /* 0x800735dc: packet layer */
        } else s0 = 8;
        s2++;
        if (s3 != s0) { s3 = s0; G_wr(0x00, (uint16_t)(s0 & 0xf)); }
    }
    /* 6. upload (0x8010c680): records written with 0x80 in chunks of 0x7f8, then run */
    {
        int p = 0;
        uint32_t entry = 0;
        while (p + 8 <= img_len) {
            uint32_t a = (uint32_t)IMG[p] << 24 | IMG[p + 1] << 16 | IMG[p + 2] << 8 | IMG[p + 3];
            uint32_t n = (uint32_t)IMG[p + 4] << 24 | IMG[p + 5] << 16 | IMG[p + 6] << 8 | IMG[p + 7];
            p += 8;
            if (!n) { entry = a; break; }
            while (n) {
                static uint8_t pl[6 + 0x7f8];
                uint32_t c = n > 0x7f8 ? 0x7f8 : n;
                pl[0] = (uint8_t)a; pl[1] = (uint8_t)(a >> 8); pl[2] = (uint8_t)(a >> 16); pl[3] = (uint8_t)(a >> 24);
                pl[4] = (uint8_t)c; pl[5] = (uint8_t)(c >> 8);
                memcpy(pl + 6, IMG + p, c);
                if (rpc(0x80, pl, (int)(6 + c), &r)) { *why = "upload write"; return -1; }
                p += (int)c; a += c; n -= c;
            }
        }
        {
            uint8_t pl[4] = { (uint8_t)entry, (uint8_t)(entry >> 8), (uint8_t)(entry >> 16), (uint8_t)(entry >> 24) };
            if (rpc(0x82, pl, 4, &r)) { *why = "run"; return -1; }
        }
    }
    /* 7. status 0xf + magic, ring reset, packet layer, control 0xf, first ping */
    if (wait_status(0xf, 0x2a30)) { *why = "status 0xf"; return -1; }
    if (G_rd(0x3a) != 0x5963) { *why = "magic after run"; return -1; }
    ring_reset();
    G_wr(0x00, 0xf);
    for (t = 0; !R.link_flag; t++) {
        pump(); recv_pkt();
        if (link_err || t > 0xb4 * TICK_POLLS) { *why = "the unit's first ping"; return -1; }
    }
    return 0;
}

static void run(const char *name, unsigned seed, unsigned odds)
{
    const uint8_t ser[6] = { 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc }, mac[6] = { 0x02, 0x00, 0x05, 0x73, 0x0e, 0xa0 };
    const char *why = "";
    reply_t r;
    int rc;
    printf("-- %s (seed %u, poll 1 in %u)\n", name, seed, odds);
    memset(&F, 0, sizeof F);
    rnd_state = seed; pump_odds = odds;
    npu_init(&U, ser, mac);
    npu_set_fitted(&U, 1);
    pump();                                                     /* the HPS attaches the unit */
    make_image();
    rc = bring_up(&why);
    CHECK(rc == 0, "%s: bring-up complete%s%s", name, rc ? " -- failed at " : "", rc ? why : "");
    if (rc) { npu_free(&U); return; }
    /* 8. identity (0x8010bf40) */
    {
        uint8_t pl[6] = { 0x00, 0x00, 0xe0, 0x80, 8, 0 };
        rc = rpc(0x81, pl, 6, &r);
        CHECK(rc == 0 && r.len == 8 && r.d[0] == 0x01 && r.d[7] == npu_crc8(r.d, 7) && !memcmp(r.d + 1, ser, 6),
              "%s: serial number at 0x80e00000 (family 01, CRC good)", name);
        pl[0] = 0x08; pl[4] = 6;
        rc = rpc(0x81, pl, 6, &r);
        CHECK(rc == 0 && r.len == 6 && !memcmp(r.d, mac, 6), "%s: MAC at 0x80e00008", name);
        pl[0] = 0x10; pl[4] = 1;
        rc = rpc(0x81, pl, 6, &r);
        CHECK(rc == 0 && r.len == 1 && r.d[0] == 1, "%s: drive present at 0x80e00010", name);
    }
    {   /* the uploaded program is there: byte sum (0x83) over the first record */
        uint8_t pl[8] = { 0x00, 0x00, 0x10, 0x80, 0x20, 0x4e, 0, 0 };   /* 0x80100000, 20000 */
        rc = rpc(0x83, pl, 8, &r);
        CHECK(rc == 0 && r.len == 4 && (uint32_t)(r.d[0] | r.d[1] << 8 | r.d[2] << 16 | (uint32_t)r.d[3] << 24) == img_sum,
              "%s: byte sum of the uploaded record matches", name);
    }
    rc = rpc(0x01, 0, 0, &r);
    CHECK(rc == 0 && r.len == 0, "%s: ping from the game answered", name);
    {
        uint8_t pl[12] = { 2, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };   /* socket(2, 1, 1) */
        rc = rpc(0x2e, pl, 12, &r);
        CHECK(rc == 0 && r.len == 4 && r.d[0] == 0xff, "%s: a socket call is answered (-1, stage 1)", name);
    }
    /* stage 2: the hard drive behind the packets -- a file written and read back
     * through the ring, the read's reply the largest packet the game takes */
    {
        static npufs_t FS;
        static uint8_t pl[8 + 0x1000];
        char root[128];
        int32_t fd, k, i, ok = 1;
        snprintf(root, sizeof root, "/tmp/npu-ring-%d/t.hdd", (int)getpid());
        npufs_init(&FS, root, "/tmp/npu-ring-ram");
        U.fs = &FS;
        memset(pl, 0, 8);
        rc = rpc(0x40, pl, 8, &r);                                 /* FileSystem_Initialize first, as the game */
        CHECK(rc == 0 && r.len == 4 && r.d[0] == 0, "%s: initialize through the ring: 0", name);
        memset(pl, 0, 0x108); strcpy((char *)pl, "atam0:/big.bin");
        pl[0x100] = 0x02; pl[0x101] = 0x06;                       /* 0x602 (DM10 0x8011bc78) */
        rc = rpc(0x41, pl, 0x108, &r);
        fd = rc == 0 && r.len == 4 ? (int32_t)(r.d[0] | r.d[1] << 8 | r.d[2] << 16 | (uint32_t)r.d[3] << 24) : -1;
        CHECK(fd >= 0, "%s: open through the ring: fd %d", name, (int)fd);
        for (k = 0; k < 2 && fd >= 0; k++) {
            pl[0] = (uint8_t)fd; pl[1] = pl[2] = pl[3] = 0;
            pl[4] = 0x00; pl[5] = 0x10; pl[6] = pl[7] = 0;               /* 0x1000 */
            for (i = 0; i < 0x1000; i++) pl[8 + i] = (uint8_t)(k * 0x1000 + i);
            rc = rpc(0x44, pl, 8 + 0x1000, &r);
            if (!(rc == 0 && r.len == 4 && r.d[0] == 0x00 && r.d[1] == 0x10)) ok = 0;
        }
        CHECK(ok, "%s: two 0x1000-byte writes through the ring", name);
        pl[0] = (uint8_t)fd; memset(pl + 1, 0, 3);
        rc = rpc(0x42, pl, 4, &r);                                          /* close, reopen for reading */
        memset(pl, 0, 0x108); strcpy((char *)pl, "atam0:/big.bin"); pl[0x100] = 1;
        rc = rpc(0x41, pl, 0x108, &r);
        fd = rc == 0 && r.len == 4 ? (int32_t)(r.d[0] | r.d[1] << 8 | r.d[2] << 16 | (uint32_t)r.d[3] << 24) : -1;
        pl[0] = (uint8_t)fd; memset(pl + 1, 0, 3); memset(pl + 4, 0, 8);   /* lseek(fd, 0, SET) */
        rc = rpc(0x45, pl, 12, &r);
        CHECK(fd >= 0 && rc == 0 && r.len == 4 && r.d[0] == 0, "%s: reopened for reading, lseek 0", name);
        pl[4] = 0x00; pl[5] = 0x20; pl[6] = pl[7] = 0;                       /* read 0x2000 -> cut to 0x10fc */
        rc = rpc(0x43, pl, 8, &r);
        ok = rc == 0 && r.len == NPUFS_REPLY_MAX && r.d[0] == 0xfc && r.d[1] == 0x10;
        for (i = 0; ok && i < 0x10fc; i++) if (r.d[4 + i] != (uint8_t)i) ok = 0;
        CHECK(ok, "%s: a read of 0x10fc bytes comes back whole (reply %d bytes)", name, r.len);
        memset(pl, 0, 0x100); strcpy((char *)pl, "atam0:/big.bin");
        rc = rpc(0x4d, pl, 0x100, &r);
        CHECK(rc == 0 && r.len == 0x44 && r.d[0] == 0 && r.d[12] == 0x00 && r.d[13] == 0x20, "%s: getstat through the ring: size 0x2000", name);
        U.fs = 0;
        npufs_close_all(&FS);
        snprintf(root, sizeof root, "rm -rf /tmp/npu-ring-%d", (int)getpid());
        if (system(root)) {}
    }
    CHECK(U.pings_back >= 1, "%s: the game answered the unit's ping (%u)", name, (unsigned)U.pings_back);
    CHECK(!link_err, "%s: no link error", name);
    /* the game reboots (OSD reset): a second bring-up on the same unit */
    rc = bring_up(&why);
    CHECK(rc == 0, "%s: second bring-up after a game restart%s%s", name, rc ? " -- failed at " : "", rc ? why : "");
    npu_free(&U);
}

int main(void)
{
    const uint8_t ser[6] = { 1, 2, 3, 4, 5, 6 }, mac[6] = { 2, 0, 0, 0, 0, 1 };
    const char *why = "";
    if (getenv("NPU_TRACE")) TR = fopen(getenv("NPU_TRACE"), "w");
    run("polled at waits only", 1, 0);
    if (TR) { fprintf(TR, "E\n"); fclose(TR); TR = 0; }
    run("polled at random", 7, 5);
    run("polled at random", 99, 2);
    run("polled at random", 2026, 11);

    /* no unit fitted: the slot is empty, the game stops at the board ID */
    printf("-- no unit\n");
    memset(&F, 0, sizeof F);
    npu_init(&U, ser, mac);
    pump();
    CHECK(fab_rd(0x3a) == 0xffff, "no unit: the slot reads 0xffff");
    CHECK(bring_up(&why) != 0 && !strcmp(why, "board ID"), "no unit: the game finds no board");
    npu_free(&U);

    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", fails);
    return fails ? 1 : 0;
}
