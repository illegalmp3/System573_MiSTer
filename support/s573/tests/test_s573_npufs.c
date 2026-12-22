/* test_s573_npufs.c -- the network unit's hard drive in a folder (s573_npufs.c).
 *
 * Requests are built as the game's driver sends them and replies read as the
 * game reads them; every offset is taken from the unit's handler named beside it
 * (the program the game uploads, docs/2026-12-14-e-amusement-network-unit-research.md
 * section 3) and the DM10 checks from DM10's GAME.DAT program (0x80010000).
 * Each S573_NPUFS_MUT_* in the Makefile restores a defect and must turn this RED. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "../s573_npufs.h"

static int fails;
#define CHECK(c, ...) do { if (c) { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } \
                           else { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static npufs_t F;
static uint8_t REP[NPUFS_REPLY_MAX];
static int rlen;

static void p32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int32_t req(uint8_t type, const uint8_t *pl, int len)
{
    rlen = npufs_request(&F, type, pl, len, REP);
    return rlen >= 4 ? (int32_t)g32(REP) : -9999;
}
/* name at +0 in a field of fn bytes, then words */
static int32_t req_name(uint8_t type, const char *name, int fn, const uint32_t *w, int nw)
{
    static uint8_t pl[0x200];
    int i;
    memset(pl, 0, sizeof pl);
    strncpy((char *)pl, name, (size_t)fn - 1);
    for (i = 0; i < nw; i++) p32(pl + fn + 4 * i, w[i]);
    return req(type, pl, fn + 4 * nw);
}
static int32_t req_words(uint8_t type, const uint32_t *w, int nw)
{
    uint8_t pl[64];
    int i;
    for (i = 0; i < nw; i++) p32(pl + 4 * i, w[i]);
    return req(type, pl, 4 * nw);
}

/* DM10 format arguments (GAME.DAT 0x8013971c, 0x14 bytes: ebfs_format("atam:0,4G",
 * "pythonfs", that, 0x14) at 0x80053260) */
static const uint32_t FMT[5] = { 8, 1, 1, 2, 0x4000 };

int main(void)
{
    char root[256], path[512];
    uint8_t pl[0x200];
    int32_t r, fd;
    struct stat st;
    int i;

    char ramroot[256];
    snprintf(root, sizeof root, "/tmp/npufs-test-%d/drmn10m.hdd", (int)getpid());
    snprintf(ramroot, sizeof ramroot, "/tmp/npufs-test-%d/ram", (int)getpid());
    npufs_init(&F, root, ramroot);

    printf("-- start-up as DM10's mt_hd_init (0x80055e40) walks it\n");
    {
        uint32_t w[1] = { 0x400 };
        r = req_words(0x37, w, 1);
        CHECK(r == 0 && rlen == 4, "0x37 (unit 0x8010ea98) answers 0");
    }
    {
        uint32_t w[2] = { 0, 0 };
        r = req_words(0x40, w, 2);
        CHECK(r == 0 && rlen == 4 && stat(root, &st) == 0 && S_ISDIR(st.st_mode), "initialize: 0, the drive's folder exists");
    }
    {   /* mount before any format: the game then formats (0x80055e88 "mount failed(need format)") */
        uint32_t w[12] = { 0 };
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "pythonfs");
        p32(pl + 0x40, 0);
        strcpy((char *)pl + 0x44, "atam:0,4G");
        r = req(0x51, pl, 0x88);
        CHECK(r < 0, "mount of an unformatted drive fails (%d)", (int)r);
        (void)w;
    }
    {   /* format(dev[0x40], fs[0x40] @0x40, arglen @0x80, args @0x84) (unit 0x8011039c) */
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "atam:0,4G");
        strcpy((char *)pl + 0x40, "pythonfs");
        p32(pl + 0x80, 0x14);
        for (i = 0; i < 5; i++) p32(pl + 0x84 + 4 * i, FMT[i]);
        r = req(0x54, pl, 0x84 + 0x14);
        CHECK(r == 0, "format: 0");
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "pythonfs");
        strcpy((char *)pl + 0x44, "atam:0,4G");
        r = req(0x51, pl, 0x88);
        CHECK(r == 0, "mount after the format: 0");
    }
    {   /* devctl("atam:", 2, 0, 0, buf, 0x20) (0x80055ec8) and the game's own check */
        uint32_t sectors = 4u << 21, b0, b1, b2, b3;
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "atam:");
        p32(pl + 0x40, 2); p32(pl + 0x44, 0); p32(pl + 0x48, 0x20);
        r = req(0x53, pl, 0x4c);
        b0 = g32(REP + 4); b1 = g32(REP + 8); b2 = g32(REP + 12); b3 = g32(REP + 16);
        CHECK(r == 0 && rlen == 4 + 0x20, "devctl 2: 0 and 0x20 bytes (got %d, %d)", (int)r, rlen);
        /* 0x80055f70..0x80055fd4 */
        CHECK(b0 == (sectors - FMT[0]) / (FMT[1] + FMT[2]) && b1 == FMT[1] && b2 == FMT[2] && b3 == (FMT[4] >> 9),
              "devctl 2 passes DM10's file system check (%#x %u %u %#x)", (unsigned)b0, (unsigned)b1, (unsigned)b2, (unsigned)b3);
    }

    printf("-- the install's file work (RAM2HDD, 0x8011ba1c..)\n");
    {
        uint32_t w[1] = { 0777 };
        r = req_name(0x4d, "atam0:/stage/i0016", 0x100, 0, 0);
        CHECK(r == -2 && rlen == 0x44, "getstat of a missing folder: -2 (the installer treats -2 as 'not there', 0x8011ba70)");
        r = req_name(0x4b, "atam0:/stage", 0x100, w, 1);
        CHECK(r == 0, "mkdir /stage");
        r = req_name(0x4b, "atam0:/stage/i0016", 0x100, w, 1);
        CHECK(r == 0, "mkdir /stage/i0016");
        r = req_name(0x4b, "atam0:/stage/i0016", 0x100, w, 1);
        CHECK(r == -17, "mkdir again: -17");
    }
    {   /* open(name[0x100], flags @0x100, mode @0x104) with 0x602 (0x8011bc78) */
        uint32_t w[2] = { 0x602, 0 };
        fd = req_name(0x41, "atam0:/stage/i0016/d0016.fcn", 0x100, w, 2);
        CHECK(fd >= 0, "open for writing (0x602): fd %d", (int)fd);
    }
    {   /* write(fd, n, data @8) (unit 0x8010f488) */
        static uint8_t wb[8 + 0x1000];
        p32(wb, (uint32_t)fd); p32(wb + 4, 0x1000);
        for (i = 0; i < 0x1000; i++) wb[8 + i] = (uint8_t)(i * 7 + 3);
        r = req(0x44, wb, 8 + 0x1000);
        CHECK(r == 0x1000, "write 0x1000: %d", (int)r);
        r = req(0x44, wb, 8 + 0x1000);
        CHECK(r == 0x1000, "write 0x1000 again: %d", (int)r);
        uint32_t c[1] = { (uint32_t)fd };
        r = req_words(0x42, c, 1);
        CHECK(r == 0, "close: 0");
        snprintf(path, sizeof path, "%s/stage/i0016/d0016.fcn", root);
        CHECK(stat(path, &st) == 0 && st.st_size == 0x2000, "the file is in the folder, 0x2000 bytes");
    }
    {   /* getstat -> iox_stat_t (unit 0x8010fc3c: reply 0x44) */
        r = req_name(0x4d, "atam0:/stage/i0016/d0016.fcn", 0x100, 0, 0);
        CHECK(r == 0 && rlen == 0x44 && (g32(REP + 4) & 0xf000) == 0x2000 && g32(REP + 12) == 0x2000,
              "getstat of the file: regular (0x2000), size 0x2000 (mode %#x size %#x)", (unsigned)g32(REP + 4), (unsigned)g32(REP + 12));
        r = req_name(0x4d, "atam0:/stage/i0016", 0x100, 0, 0);
        CHECK(r == 0 && (g32(REP + 4) & 0xf000) == 0x1000, "getstat of the folder: directory (0x1000)");
    }
    {   /* read(fd, n) -> result, data (unit 0x8010f3b4: reply 4 + result) */
        uint32_t w[2] = { 1, 0 }, rd[2], sk[3];
        fd = req_name(0x41, "atam0:/stage/i0016/d0016.fcn", 0x100, w, 2);
        CHECK(fd >= 0, "open for reading (1)");
        sk[0] = (uint32_t)fd; sk[1] = 0x0ffe; sk[2] = 0;
        r = req_words(0x45, sk, 3);
        CHECK(r == 0x0ffe, "lseek SET 0xffe: %d", (int)r);
        rd[0] = (uint32_t)fd; rd[1] = 4;
        r = req_words(0x43, rd, 2);
        CHECK(r == 4 && rlen == 8 && REP[4] == (uint8_t)(0xffe * 7 + 3) && REP[7] == (uint8_t)(1 * 7 + 3),
              "read 4 across the two writes: data after the result word");
        sk[1] = 0; sk[2] = 2;
        r = req_words(0x45, sk, 3);
        CHECK(r == 0x2000, "lseek END: 0x2000");
        rd[1] = 0x100;
        r = req_words(0x43, rd, 2);
        CHECK(r == 0 && rlen == 4, "read at the end: 0, no data");
        sk[1] = 0; sk[2] = 0; req_words(0x45, sk, 3);
        rd[1] = 0x4000;
        r = req_words(0x43, rd, 2);
        CHECK(r == NPUFS_REPLY_MAX - 4 && rlen == NPUFS_REPLY_MAX, "a read larger than a packet is cut to %#x", NPUFS_REPLY_MAX - 4);
        uint32_t c[1] = { (uint32_t)fd };
        req_words(0x42, c, 1);
        r = req_words(0x42, c, 1);
        CHECK(r == -9, "close twice: -9");
    }
    {   /* dopen / dread (iox_dirent_t: stat 0x40 + name 0x100 + 4, reply 0x148) / dclose */
        int seen = 0, n = 0;
        uint32_t d[1];
        fd = req_name(0x47, "atam0:/stage/i0016", 0x100, 0, 0);
        CHECK(fd >= 0, "dopen: %d", (int)fd);
        d[0] = (uint32_t)fd;
        for (i = 0; i < 8; i++) {
            r = req_words(0x49, d, 1);
            if (r <= 0) break;
            n++;
            if (!strcmp((char *)REP + 4 + 0x40, "d0016.fcn") && g32(REP + 4 + 8) == 0x2000 && rlen == 0x148) seen = 1;
        }
        CHECK(r == 0 && seen, "dread lists d0016.fcn with its size, then 0 (%d entries)", n);
        r = req_words(0x48, d, 1);
        CHECK(r == 0, "dclose: 0");
        fd = req_name(0x47, "atam:/", 0x100, 0, 0);
        d[0] = (uint32_t)fd; seen = 0;
        for (i = 0; i < 8; i++) {
            r = req_words(0x49, d, 1);
            if (r <= 0) break;
            if (strstr((char *)REP + 4 + 0x40, "npufs")) seen = 1;
        }
        req_words(0x48, d, 1);
        CHECK(!seen, "the drive's root never shows the stand-in's own format file");
    }
    {   /* rename(old, new @0x100), remove, rmdir */
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "atam0:/stage/i0016/d0016.fcn");
        strcpy((char *)pl + 0x100, "atam0:/stage/i0016/x.fcn");
        r = req(0x4f, pl, 0x200);
        CHECK(r == 0, "rename");
        r = req_name(0x4c, "atam0:/stage/i0016", 0x100, 0, 0);
        CHECK(r < 0, "rmdir of a folder with a file in it fails (%d)", (int)r);
        r = req_name(0x4a, "atam0:/stage/i0016/x.fcn", 0x100, 0, 0);
        CHECK(r == 0, "remove");
        r = req_name(0x4c, "atam0:/stage/i0016", 0x100, 0, 0);
        CHECK(r == 0, "rmdir");
    }
    {   /* nothing leaves the folder */
        uint32_t w[2] = { 0x602, 0 };
        r = req_name(0x41, "atam0:/../escape.bin", 0x100, w, 2);
        CHECK(r < 0, "a name with .. is refused (%d)", (int)r);
        snprintf(path, sizeof path, "%s/../escape.bin", root);
        CHECK(stat(path, &st) != 0, "nothing was made outside the folder");
    }
    {   /* What sessions 94/95 did at every start, in order: the unit's RAM disk is
         * formatted and mounted ("ram:80500000,9M"), then the drive is mounted and its
         * devctl checked. The RAM disk's format must not touch the drive: on the console
         * it emptied the drive, the check then failed and the game formatted the drive,
         * losing the 78 songs it had just installed. */
        uint32_t w[2] = { 0x602, 0 }, c[1];
        uint8_t wb[12];
        static const uint32_t RAMFMT[5] = { 8, 1, 1, 2, 0x4000 };
        uint32_t sectors = 4u << 21;
        fd = req_name(0x41, "atam:/stage/i0016/data_ver.bin", 0x100, w, 2);
        if (fd < 0) { req_name(0x4b, "atam:/stage/i0016", 0x100, w, 1); fd = req_name(0x41, "atam:/stage/i0016/data_ver.bin", 0x100, w, 2); }
        p32(wb, (uint32_t)fd); p32(wb + 4, 4); p32(wb + 8, 0x01020304);
        req(0x44, wb, 12);
        c[0] = (uint32_t)fd; req_words(0x42, c, 1);
        npufs_close_all(&F);                                   /* power off; the next start */
        npufs_init(&F, root, ramroot);
        { uint32_t i2[2] = { 0x80300000u, 0x80000 }; req_words(0x40, i2, 2); }
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "ram:80500000,9M"); strcpy((char *)pl + 0x40, "pythonfs");
        p32(pl + 0x80, 0x14); for (i = 0; i < 5; i++) p32(pl + 0x84 + 4 * i, RAMFMT[i]);
        r = req(0x54, pl, 0x84 + 0x14);
        CHECK(r == 0, "format of the RAM disk: 0");
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "pythonfs"); strcpy((char *)pl + 0x44, "ram:80500000,9M");
        r = req(0x51, pl, 0x88);
        CHECK(r == 0, "mount of the RAM disk: 0");
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "pythonfs"); strcpy((char *)pl + 0x44, "atam:0,4G");
        r = req(0x51, pl, 0x88);
        CHECK(r == 0, "mount of the drive after the RAM disk's format: 0 (%d)", (int)r);
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "atam:");
        p32(pl + 0x40, 2); p32(pl + 0x44, 0); p32(pl + 0x48, 0x20);
        r = req(0x53, pl, 0x4c);
        CHECK(r == 0 && g32(REP + 4) == (sectors - FMT[0]) / (FMT[1] + FMT[2]) && g32(REP + 16) == (FMT[4] >> 9),
              "the drive still passes DM10's check, so the game does not format it");
        snprintf(path, sizeof path, "%s/stage/i0016/data_ver.bin", root);
        CHECK(stat(path, &st) == 0 && st.st_size == 4, "an installed file survives the next start");
        {   /* the RAM disk is its own folder */
            uint32_t w2[2] = { 0x602, 0 };
            fd = req_name(0x41, "ram:/tmp.bin", 0x100, w2, 2);
            c[0] = (uint32_t)fd; req_words(0x42, c, 1);
            snprintf(path, sizeof path, "%s/tmp.bin", ramroot);
            CHECK(fd >= 0 && stat(path, &st) == 0, "ram:/tmp.bin lands in the RAM disk's folder");
            snprintf(path, sizeof path, "%s/tmp.bin", root);
            CHECK(stat(path, &st) != 0, "and not on the drive");
        }
        {   /* chdir is per device (session 94: chdir(atam:/), chdir(atam:stage/), open(atam:data_ver.bin)) */
            req_name(0x50, "atam:/", 0x100, 0, 0);
            req_name(0x50, "atam:stage/", 0x100, 0, 0);
            req_name(0x50, "atam:i0016/", 0x100, 0, 0);
            req_name(0x50, "ram:/", 0x100, 0, 0);
            r = req_name(0x4d, "atam:data_ver.bin", 0x100, 0, 0);
            CHECK(r == 0 && g32(REP + 12) == 4, "a relative name follows its own device's chdir");
            req_name(0x50, "atam:/", 0x100, 0, 0);
        }
    }
    {   /* "songs saved": not between two files of an install, once after it, never for reads or the RAM disk */
        uint32_t w2[2] = { 0x602, 0 }, c[1]; uint64_t now = 1000000; uint32_t got;
        static const uint32_t gap[4] = { 100, 6700, 2300, 6700 };
        npufs_settled(&F, now, NPUFS_QUIET_MS); npufs_settled(&F, now + 60000, NPUFS_QUIET_MS); now += 120000;
        for (i = 0, got = 0; i < 4; i++) {
            fd = req_name(0x41, "atam:/s.bin", 0x100, w2, 2);
            memset(pl, 0, sizeof pl); p32(pl, (uint32_t)fd); p32(pl + 4, 1000); req(0x44, pl, 1008);
            c[0] = (uint32_t)fd; req_words(0x42, c, 1);
            for (r = 0; r < (int)gap[i]; r += 50) got += npufs_settled(&F, now + (uint64_t)r, NPUFS_QUIET_MS);
            now += gap[i];
        }
        CHECK(got == 0, "gaps of 6.7 s between files (as logged) do not count as finished");
        for (r = 0, i = 0; r < 60000; r += 50) if ((got = npufs_settled(&F, now + (uint64_t)r, NPUFS_QUIET_MS))) { i++; CHECK(got == 4000, "after 10 s of quiet: %u bytes to save", got); }
        CHECK(i == 1, "and it says so once");
        now += 60000;
        fd = req_name(0x41, "ram:/s.bin", 0x100, w2, 2);
        p32(pl, (uint32_t)fd); p32(pl + 4, 1000); req(0x44, pl, 1008); c[0] = (uint32_t)fd; req_words(0x42, c, 1);
        w2[0] = 1; fd = req_name(0x41, "atam:/s.bin", 0x100, w2, 2); c[0] = (uint32_t)fd; req_words(0x42, c, 1);
        for (r = 0, got = 0; r < 60000; r += 50) got += npufs_settled(&F, now + (uint64_t)r, NPUFS_QUIET_MS);
        CHECK(got == 0, "playing (reads, the RAM disk) never says it");
    }
    {   /* a format empties the drive */
        uint32_t w[1] = { 0777 };
        req_name(0x4b, "atam0:/D40", 0x100, w, 1);
        memset(pl, 0, sizeof pl);
        strcpy((char *)pl, "atam:0,4G");
        strcpy((char *)pl + 0x40, "pythonfs");
        p32(pl + 0x80, 0x14);
        for (i = 0; i < 5; i++) p32(pl + 0x84 + 4 * i, FMT[i]);
        r = req(0x54, pl, 0x84 + 0x14);
        snprintf(path, sizeof path, "%s/D40", root);
        CHECK(r == 0 && stat(path, &st) != 0, "format empties the drive");
        r = req_name(0x4d, "atam0:/stage", 0x100, 0, 0);
        CHECK(r == -2, "and /stage is gone");
    }
    r = req(0x2e, pl, 12);
    CHECK(rlen == -1, "a socket type is not ours (the caller answers it)");

    npufs_close_all(&F);
    {
        char cmd[600];
        snprintf(cmd, sizeof cmd, "rm -rf /tmp/npufs-test-%d", (int)getpid());
        if (system(cmd)) {}
    }
    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS (s573_npufs)\n", fails);
    return fails ? 1 : 0;
}
