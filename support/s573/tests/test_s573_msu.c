/* test_s573_msu.c -- the Multisession Unit's server (s573_msu.c) against bytes
 * from the line and from the unit's program.
 *
 * Inputs are the frames DrumMania 5th Mix sent on the SuperStation One
 * (session 19, 2026-12-04, s573msu monitor) and frames built the same way. The
 * expected replies were computed outside this code (Python, RFC 1662 FCS-16,
 * RFC 1055 SLIP) from what GXA25PWB.EBF sends (docs/2026-12-03-multisession-unit.md).
 *
 * make -C support/s573/tests msu        (msu-red: the same test with the stage-1
 * monitor's behaviour -- no unit answering -- must fail)
 * Released under the GNU GPL v2. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../s573_msu.h"

static int errors;
#define CHECK(c, ...) do { if (c) { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } \
                           else { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); errors++; } } while (0)

static msu_t m;

static int feed(const uint8_t *p, int n)
{
    int i, took = 0;
    for (i = 0; i < n; i++) took += msu_rx_byte(&m, p[i]);
    return took;
}

/* one service pass for every client (the unit polls all four; only id 1 has a
 * cabinet), returns client 1's bytes */
static int pass(uint8_t *out)
{
#ifdef MSU_TEST_RED
    (void)out;
    return 0;                                   /* stage 1: nobody answers */
#else
    uint8_t junk[2048];
    int n = msu_poll(&m, 1, out, 2048);
    msu_poll(&m, 2, junk, sizeof junk);
    msu_poll(&m, 3, junk, sizeof junk);
    msu_poll(&m, 4, junk, sizeof junk);
    return n;
#endif
}

static int same(const uint8_t *a, int an, const uint8_t *b, int bn) { return an == bn && memcmp(a, b, (size_t)an) == 0; }

static void hex(const char *t, const uint8_t *p, int n)
{
    int i; printf("      %s:", t); for (i = 0; i < n; i++) printf(" %02x", p[i]); printf("\n");
}

int main(void)
{
    /* the game's frames, as captured (session 19) */
    static const uint8_t reg1[] = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x11,0x01, 0x05,0x28, 0xc0 };
    static const uint8_t reg2[] = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x21,0x01, 0xa7,0x9e, 0xc0 };
    /* frames built the game's way */
    static const uint8_t chk[]  = { 0xc0, 0x00,0x01, 0x20, 0x16,0xfe, 0xc0 };
    static const uint8_t q04[]  = { 0xc0, 0x00,0x21, 0x04,0x01,0x0a, 0x7c,0x89, 0xc0 };
    static const uint8_t ping[] = { 0xc0, 0x00,0x21, 0x1e, 0xd8,0x05, 0xc0 };
    static const uint8_t unk[]  = { 0xc0, 0x00,0x21, 0x40,0x01,0x02, 0x23,0x60, 0xc0 };
    static const uint8_t bad[]  = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x11,0x01, 0x05,0x29, 0xc0 };
    /* the unit's answers */
    static const uint8_t r_reg1[]  = { 0xc0,0x00,0x02,0x03,0x01,0x01,0x11,0xc6,0x86,0xc0 };
    static const uint8_t r_nt1[]   = { 0xc0,0x00,0x02,0x01,0x11,0xb6,0x51,0xc0 };
    static const uint8_t r_reg2[]  = { 0xc0,0x00,0x02,0x03,0x01,0x01,0x21,0x45,0xb7,0xc0 };
    static const uint8_t r_chk[]   = { 0xc0,0x00,0x02,0x21,0x04,0x00,0x00,0x00,0x00,0x93,0x18,0xc0 };
    static const uint8_t r_q04[]   = { 0xc0,0x00,0x02,0x05,0x0a,'G','E','A','2','5','J','A','A',0x21,0x01,0xc8,0x12,0xc0 };
    static const uint8_t r_ping[]  = { 0xc0,0x00,0x02,0x1f,0x0a,0x1d,0xc0 };
    uint8_t out[2048];
    int n, i, nt;

    msu_init(&m);
    printf("-- the FCS: the captured frame checks out (RFC 1662 residue 0xf0b8)\n");
    CHECK(msu_fcs16(0xffff, reg1 + 1, sizeof reg1 - 2) == 0xf0b8, "residue 0xf0b8 over the game's frame");

    printf("-- nothing owed, nothing sent\n");
    n = pass(out);
    CHECK(n == 0, "an idle unit stays quiet (%d bytes)", n);

    printf("-- unit check before registering (test mode)\n");
    CHECK(feed(chk, sizeof chk) == 1, "20 from an unregistered cabinet is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_chk, sizeof r_chk), "-> 21 04 00000000 (status good), to cabinet 1");

    printf("-- the game's first registration\n");
    CHECK(feed(reg1, sizeof reg1) == 1, "02 0a GEA25JAA 11 01 is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_reg1, sizeof r_reg1), "-> 03 01 (you are cabinet 1) + 01 11 (gen 1, members {1}) in one frame");
    for (nt = 1, i = 0; i < 5; i++) {
        n = pass(out);
        if (n) { nt++; CHECK(same(out, n, r_nt1, sizeof r_nt1), "-> 01 11 again (notice %d)", nt); }
    }
    CHECK(nt == 4, "the membership notice goes four times (%d)", nt);
    n = pass(out);
    CHECK(n == 0, "then silence");

    printf("-- the keep-alive: next second's registration (new sequence nibble)\n");
    CHECK(feed(reg2, sizeof reg2) == 1, "02 0a GEA25JAA 21 01 is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_reg2, sizeof r_reg2), "-> 03 01 + 01 21 (gen 2)");
    for (i = 0; i < 3; i++) pass(out);

    printf("-- registered: whose id is cabinet 1?\n");
    CHECK(feed(q04, sizeof q04) == 1, "04 01 0a is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_q04, sizeof r_q04), "-> 05 0a GEA25JAA 21 01 (the stored registration)");

    printf("-- ping\n");
    CHECK(feed(ping, sizeof ping) == 1, "1e is taken");
    n = pass(out);
    CHECK(same(out, n, r_ping, sizeof r_ping), "-> 1f");

    printf("-- a bad FCS is dropped\n");
    CHECK(feed(bad, sizeof bad) == 0, "frame with a wrong FCS not taken");
    n = pass(out);
    CHECK(n == 0, "no answer to it");

    printf("-- a type this unit does not answer yet\n");
    CHECK(feed(unk, sizeof unk) == 1, "frame taken");
    printf("      note: %s\n", msu_note());
    CHECK(strstr(msu_note(), "type 40 not answered") != NULL, "logged as not answered");
    n = pass(out);
    CHECK(n == 0, "no answer");

    if (errors == 0) printf("RESULT: PASS (s573_msu)\n");
    else printf("RESULT: FAIL (s573_msu, %d errors)\n", errors);
    return errors != 0;
}
