/* test_s573_eamuse.c -- when the e-Amusement unit is plugged in (s573_eamuse.c).
 * RED: S573_EAMUSE_MUT_ALWAYS, S573_EAMUSE_MUT_ANY_FOLDER. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../s573_eamuse.h"
static int fails;
#define CHECK(c, ...) do { int ok_ = !!(c); printf(ok_ ? "  ok: " : "  FAIL: "); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)
static int is(const char *f, const char *d) { const char *g = s573_eamuse_drive(f); return d ? g && !strcmp(g, d) : !g; }
int main(void)
{
    char r[200], p[400], c[500];
    FILE *f;
    CHECK(is("../usb1/games/System573/drmn10m.chd", "drmn10m") && is("drmn10m.sav", "drmn10m"), "a disc and a save by the set's name");
    CHECK(is("../usb0/games/System573/pcnfrk9m/d09jaa02.chd", "drmn9m") && is("drmn9ma.sav", "drmn9m") && is("gtfrk10ma.chd", "gtfrk10m"), "MAME's disc name; both versions share a drive");
    CHECK(is("ddrextrm.chd", 0) && is("gtrfrk9m.chd", 0) && is("drmn8m.sav", 0) && is("", 0) && is(0, 0), "every other title: none");
    CHECK(is("drmn9ma_eamuse.chd", "drmn9m") && is("ddrextrm_eamuse.chd", 0), "the launcher's name for the data disc");
    CHECK(s573_eamuse_is_data_disc("a/d40jca02.chd") && s573_eamuse_is_data_disc("d39jba02.chd") && s573_eamuse_is_data_disc("d10jba02.chd") && s573_eamuse_is_data_disc("d09jca02.chd") && s573_eamuse_is_data_disc("gtfrk11m_eamuse.chd"), "the four data discs, and the launcher's name");
    CHECK(!s573_eamuse_is_data_disc("d40jaa02.chd") && !s573_eamuse_is_data_disc("drmn10m.chd") && !s573_eamuse_is_data_disc("d10jab01.chd") && !s573_eamuse_is_data_disc("c36jaa02.chd"), "a game disc is not one");
    snprintf(r, sizeof r, "/tmp/eamuse-test-%d", (int)getpid());
    CHECK(!s573_eamuse_has_songs(r), "no drive folder: no songs");
    mkdir(r, 0755); snprintf(p, sizeof p, "%s/stage", r); mkdir(p, 0755);
    CHECK(!s573_eamuse_has_songs(r), "a drive the game only formatted: no songs");
    snprintf(p, sizeof p, "%s/stage/i0016", r); mkdir(p, 0755);
    CHECK(!s573_eamuse_has_songs(r), "an install that stopped inside its first song: no songs");
    snprintf(p, sizeof p, "%s/stage/i0016/data_ver.bin", r); f = fopen(p, "wb"); if (f) { fwrite("\1\1\376\376", 1, 4, f); fclose(f); }
    CHECK(s573_eamuse_has_songs(r), "one finished song is enough");
    snprintf(c, sizeof c, "rm -rf /tmp/eamuse-test-%d", (int)getpid()); if (system(c)) {}
    CHECK(!s573_eamuse_fit(S573_NPU_AUTO, 0, 0), "auto, a normal launch, nothing installed: the slot stays empty");
    CHECK(s573_eamuse_fit(S573_NPU_AUTO, 1, 0) && s573_eamuse_fit(S573_NPU_AUTO, 0, 1), "auto: plugged in to install, and once songs are there");
    CHECK(s573_eamuse_fit(1, 0, 0) && !s573_eamuse_fit(0, 1, 1), "npu=1 always, npu=0 never");
    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS (s573_eamuse)\n", fails);
    return fails != 0;
}
