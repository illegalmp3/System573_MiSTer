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

/* DrumMania 10th Mix (session 22, 2026-12-05): after it registers it sends the
 * session-play setup (58 60 62 4c x4 50 4a) and waits for the answers. The
 * three game frames below are as captured; the unit's answers follow
 * GXA25PWB.EBF's handlers (0x80012e10) and pass order (0x80012e78), encoded
 * outside this code (Python, RFC 1662 / RFC 1055). */
static void dm10(void)
{
    static const uint8_t reg[]  = { 0xc0, 0x0f,0x01, 0x02,0x0a, 'G','C','D','4','0','J','A','A', 0x11,0x01, 0xd5,0xc8, 0xc0 };
    static const uint8_t seg[]  = { 0xc0, 0x00,0x21, 0xff,0x00,0x00,0x0c, 0x04,0x01,0x0a, 0x04,0x02,0x0a, 0x04,0x03,0x0a, 0x04,0x04,0x0a, 0x9d,0x6c, 0xc0 };
    static const uint8_t ack[]  = { 0xc0, 0x00,0x21, 0xff,0x0c,0x30,0x00, 0x89,0x4a, 0xc0 };
    static const uint8_t sess[] = { 0xc0, 0x00,0x21, 0xff,0x0c,0x30,0x12, 0x58,0x00, 0x60,0x00, 0x62,0x00,
                                    0x4c,0x00, 0x4c,0x01, 0x4c,0x02, 0x4c,0x03, 0x50,0x00,0x00,0x01, 0xcd,0x63, 0xc0 };
    static const uint8_t s4a[]  = { 0xc0, 0x00,0x21, 0xff,0x1e,0x30,0x02, 0x4a,0x00, 0xab,0x15, 0xc0 };
    /* built the game's way: 4c 04 (report client 0's position every tick),
     * 40 03 "A01", 50 00 00 10 (routing field 2: refused), 68 */
    static const uint8_t g10_more[] = { 0xc0, 0x00, 0x21, 0xff, 0x20, 0x3e, 0x0c, 0x4c, 0x04, 0x40, 0x03, 0x41, 0x30, 0x31, 0x50, 0x00, 0x00, 0x10, 0x68, 0x7b, 0x0a, 0xc0 };
    static const uint8_t r10_reg[]  = { 0xc0, 0x00, 0x02, 0x03, 0x01, 0x01, 0x11, 0xc6, 0x86, 0xc0 };
    static const uint8_t r10_q[]    = { 0xc0, 0x00, 0x02, 0xff, 0x00, 0x0c, 0x30, 0x05, 0x0a, 0x47, 0x43, 0x44, 0x34, 0x30, 0x4a, 0x41, 0x41, 0x11, 0x01, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9d, 0x53, 0xc0 };
    static const uint8_t r10_sess[] = { 0xc0, 0x00, 0x02, 0xff, 0x30, 0x1e, 0x0a, 0x4d, 0x01, 0x51, 0x01, 0x59, 0x01, 0x61, 0x01, 0x63, 0x01, 0x57, 0xd0, 0xc0 };
    static const uint8_t r10_4b[]   = { 0xc0, 0x00, 0x02, 0xff, 0x3a, 0x20, 0x02, 0x4b, 0x01, 0x37, 0x58, 0xc0 };
    static const uint8_t r10_47a[]  = { 0xc0, 0x00, 0x02, 0xff, 0x3c, 0x20, 0x02, 0x47, 0x01, 0x0f, 0xca, 0xc0 };
    static const uint8_t r10_more[] = { 0xc0, 0x00, 0x02, 0xff, 0x3e, 0x2c, 0x08, 0x41, 0x01, 0x4d, 0x01, 0x51, 0x00, 0x69, 0x01, 0xec, 0x10, 0xc0 };
    static const uint8_t r10_pos47[] = { 0xc0, 0x00, 0x02, 0x4e, 0x00, 0x00, 0x00, 0xff, 0x46, 0x2c, 0x02, 0x47, 0x01, 0xd4, 0xab, 0xc0 };
    static const uint8_t r10_pos[]  = { 0xc0, 0x00, 0x02, 0x4e, 0x00, 0x00, 0x00, 0xf2, 0x59, 0xc0 };
    uint8_t out[2048] = { 0 };
    int n, i;

    printf("-- DrumMania 10th Mix: registration as captured (header 0f 01)\n");
    msu_init(&m);
    msu_set_time(&m, 100000);
    CHECK(feed(reg, sizeof reg) == 1, "02 0a GCD40JAA 11 01 is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_reg, sizeof r10_reg), "-> 03 01 + 01 11");
    for (i = 0; i < 3; i++) pass(out);
    CHECK(feed(seg, sizeof seg) == 1, "the four 04 requests are taken");
    n = pass(out);
    CHECK(same(out, n, r10_q, sizeof r10_q), "-> the four 05 answers (as the unit sent them in session 22)");
    CHECK(feed(ack, sizeof ack) == 1, "acknowledged");

    printf("-- the session-play setup (session 22's segment, left unanswered then)\n");
    CHECK(feed(sess, sizeof sess) == 1, "ff 0c 30 12 58 00 60 00 62 00 4c 00..03 50 00 00 01 is taken");
    printf("      note: %s\n", msu_note());
    CHECK(msu_note()[0] == 0, "nothing left unanswered");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_sess, sizeof r10_sess),
          "-> ff 30 1e 0a: 4d 01 51 01 59 01 61 01 63 01 (one 4d for the four 4c, in the unit's pass order)");
    CHECK(feed(s4a, sizeof s4a) == 1, "ff 1e 30 02 4a 00 is taken");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_4b, sizeof r10_4b), "-> ff 3a 20 02: 4b 01");
    CHECK(m.session_msgs == 9, "nine session requests counted (%u)", m.session_msgs);
    n = pass(out);
    CHECK(n == 0, "the 4a is not done until the unit's next tick");
    msu_tick(&m);
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_47a, sizeof r10_47a),
          "after the tick: ff 3c 20 02 47 01 -- the audio task's done (0x80006b28), what the game's loader waits for");

    printf("-- the rest of the set, built: 4c 04, 40 03 A01, 50 00 00 10, 68\n");
    CHECK(feed(g10_more, sizeof g10_more) == 1, "taken (and our 0x0e bytes acknowledged)");
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_more, sizeof r10_more), "-> 41 01 4d 01 51 00 (field 2 refused) 69 01");
    CHECK(strcmp(m.c[0].sp.name, "A01") == 0, "the 40 message's name kept (\"%s\")", m.c[0].sp.name);
    n = pass(out);
    CHECK(n == 0, "nothing until a tick");
    msu_tick(&m);
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r10_pos47, sizeof r10_pos47),
          "after one 16 ms tick: 4e 00 00 00 straight in the frame (position 0), then the 40's done: ff 46 2c 02 47 01");
    CHECK(m.c[0].sp.playing == 1, "a done 40 marks the track playing (0x80000ff4)");
    msu_tick(&m);
    n = pass(out);
    CHECK(same(out, n, r10_pos, sizeof r10_pos), "and again every tick (interval 04 >> 2 = 1)");

    printf("-- the 16 ms tick drops a cabinet silent for 10 s\n");
    msu_set_time(&m, 100000 + 10000);
    msu_tick(&m);
    CHECK(m.c[0].registered, "10.000 s: still registered");
    msu_set_time(&m, 100000 + 10001);
    msu_tick(&m);
    printf("      note: %s\n", msu_note());
    CHECK(!m.c[0].registered && strstr(msu_note(), "silent") != NULL, "10.001 s: dropped");
}

/* DM10 session 92 (2026-12-21): the OSD paused the game for ~9 minutes on the
 * Select Music screen; the unit's clock ran on, dropped the cabinet after 10 s,
 * and the resumed game got "Network error (3/--/--)". The unit's clock now stops
 * with the core (msu_clock_step), so the same pause drops nobody. */
static void pause_clock(void)
{
    static const uint8_t reg[] = { 0xc0, 0x0f,0x01, 0x02,0x0a, 'G','C','D','4','0','J','A','A', 0x11,0x01, 0xd5,0xc8, 0xc0 };
    uint8_t out[2048];
    uint64_t unit = 200000, wall = 5000, prev = 5000;
    int k;
    printf("-- a 9-minute core pause does not drop the cabinet (DM10, session 92)\n");
    msu_init(&m);
    msu_set_time(&m, (uint32_t)unit);
    CHECK(feed(reg, sizeof reg) == 1, "registration taken");
    pass(out);
    CHECK(m.c[0].registered, "client 1 registered");
    for (k = 0; k < 9 * 60 * 10; k++) {           /* 100 ms polls, the core paused throughout */
        wall += 100;
        unit = msu_clock_step(unit, prev, wall, 1); prev = wall;
        msu_set_time(&m, (uint32_t)unit);
        msu_tick(&m);
    }
    CHECK(m.c[0].registered, "after 9 minutes paused: still registered");
    for (k = 0; k < 20; k++) {                    /* running again, 2 s, the cabinet still silent */
        wall += 100;
        unit = msu_clock_step(unit, prev, wall, 0); prev = wall;
        msu_set_time(&m, (uint32_t)unit);
        msu_tick(&m);
    }
    CHECK(m.c[0].registered, "2 s after the pause: still registered");
    CHECK(unit - 200000 == 2000, "the unit's clock moved only while running (%u ms)", (unsigned)(unit - 200000));
    for (k = 0; k < 90; k++) {                    /* 9 s more of real silence: the 10 s rule still holds */
        wall += 100;
        unit = msu_clock_step(unit, prev, wall, 0); prev = wall;
        msu_set_time(&m, (uint32_t)unit);
        msu_tick(&m);
    }
    CHECK(!m.c[0].registered, "11 s of running silence: dropped, as the unit does");
}

int main(void)
{
    /* the game's frames, as captured (session 19) */
    static const uint8_t reg1[] = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x11,0x01, 0x05,0x28, 0xc0 };
    static const uint8_t reg2[] = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x21,0x01, 0xa7,0x9e, 0xc0 };
    /* frames built the game's way */
    static const uint8_t chk[]  = { 0xc0, 0x00,0x01, 0x20, 0x16,0xfe, 0xc0 };
    static const uint8_t seg[]  = { 0xc0, 0x00,0x21, 0xff,0x00,0x00,0x0c, 0x04,0x01,0x0a, 0x04,0x02,0x0a, 0x04,0x03,0x0a, 0x04,0x04,0x0a, 0x9d,0x6c, 0xc0 };
    static const uint8_t ack[]  = { 0xc0, 0x00,0x21, 0xff,0x0c,0x30,0x00, 0x89,0x4a, 0xc0 };
    static const uint8_t empty[]= { 0xc0, 0x00,0x21, 0xcc,0x3f, 0xc0 };
    static const uint8_t ping[] = { 0xc0, 0x00,0x21, 0x1e, 0xd8,0x05, 0xc0 };
    static const uint8_t unk[]  = { 0xc0, 0x00,0x21, 0x40,0x01,0x02, 0x23,0x60, 0xc0 };
    static const uint8_t bad[]  = { 0xc0, 0x00,0x01, 0x02,0x0a, 'G','E','A','2','5','J','A','A', 0x11,0x01, 0x05,0x29, 0xc0 };
    /* the unit's answers */
    static const uint8_t r_reg1[]  = { 0xc0,0x00,0x02,0x03,0x01,0x01,0x11,0xc6,0x86,0xc0 };
    static const uint8_t r_nt1[]   = { 0xc0,0x00,0x02,0x01,0x11,0xb6,0x51,0xc0 };
    static const uint8_t r_reg2[]  = { 0xc0,0x00,0x02,0x03,0x01,0x01,0x21,0x45,0xb7,0xc0 };
    static const uint8_t r_chk[]   = { 0xc0,0x00,0x02,0x21,0x04,0x00,0x00,0x00,0x00,0x93,0x18,0xc0 };
    static const uint8_t r_q[] = { 0xc0, 0x00, 0x02, 0xff, 0x00, 0x0c, 0x30, 0x05, 0x0a, 0x47, 0x45, 0x41, 0x32, 0x35, 0x4a, 0x41, 0x41, 0x21, 0x01, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa6, 0x2a, 0xc0 };
    static const uint8_t r_ping[]  = { 0xc0,0x00,0x02,0x1f,0x0a,0x1d,0xc0 };
    uint8_t out[2048] = { 0 };
    int n, i, nt;

    msu_init(&m);
    msu_set_time(&m, 0);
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

    printf("-- registered: the game asks for cabinets 1-4 on the stream (frame from session 20)\n");
    CHECK(feed(seg, sizeof seg) == 1, "ff 00 00 0c 04 01 0a 04 02 0a 04 03 0a 04 04 0a is taken");
    msu_set_time(&m, 1000);
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_q, sizeof r_q), "-> ff 00 0c 30 + 05 0a <cabinet 1's id> + three 05 0a <nobody>");
    n = pass(out);
    CHECK(n == 0, "nothing more until the segment is acknowledged or times out");
    printf("-- no acknowledgement within the unit's 50 ms (RTO 400 / 8): the segment goes again\n");
    msu_set_time(&m, 1050);
    n = pass(out);
    CHECK(n == 0, "at 50 ms: not yet");
    msu_set_time(&m, 1051);
    n = pass(out); hex("sent", out, n);
    CHECK(same(out, n, r_q, sizeof r_q), "at 51 ms: the same segment again (go back to the oldest)");
    CHECK(m.retransmits == 1, "one retransmission counted");
    printf("-- the game acknowledges all 0x30 bytes\n");
    msu_set_time(&m, 1060);
    CHECK(feed(ack, sizeof ack) == 1, "ff 0c 30 00 is taken");
    n = pass(out);
    CHECK(n == 0, "an acknowledgement alone is not answered");
    msu_set_time(&m, 2000);
    n = pass(out);
    CHECK(n == 0, "and nothing is resent later");
    CHECK(m.c[0].st.rto == 400, "RTT 9 ms: the RTO stays at its 400 floor (%d)", (int)m.c[0].st.rto);
    printf("-- the same segment again (the game resending): already delivered, not answered twice\n");
    CHECK(feed(seg, sizeof seg) == 1, "duplicate taken");
    n = pass(out);
    CHECK(n == 0, "no second set of answers");
    printf("-- the game's empty frames (55 a second in session 20)\n");
    CHECK(feed(empty, sizeof empty) == 1, "00 21 + FCS taken");
    n = pass(out);
    CHECK(n == 0, "not answered");

    printf("-- ping\n");
    CHECK(feed(ping, sizeof ping) == 1, "1e is taken");
    n = pass(out);
    CHECK(same(out, n, r_ping, sizeof r_ping), "-> 1f");

    printf("-- a bad FCS is dropped\n");
    CHECK(feed(bad, sizeof bad) == 0, "frame with a wrong FCS not taken");
    n = pass(out);
    CHECK(n == 0, "no answer to it");

    printf("-- a type this unit does not answer yet, straight in a frame\n");
    CHECK(feed(unk, sizeof unk) == 1, "frame taken");
    printf("      note: %s\n", msu_note());
    CHECK(strstr(msu_note(), "type 40 in a frame not answered") != NULL, "logged as not answered");
    n = pass(out);
    CHECK(n == 0, "no answer");

    dm10();
    pause_clock();

    if (errors == 0) printf("RESULT: PASS (s573_msu)\n");
    else printf("RESULT: FAIL (s573_msu, %d errors)\n", errors);
    return errors != 0;
}
