/* test_s573_flashpatch.c -- a flash image served in 1 KB blocks, as Main serves
 * slot 4: changed on the way in, original on the way back, boot checksums kept.
 * The images here are made up (the places plus noise): there is no game data here.
 * With a real image: ./test_flashpatch drmn10m.sav FILE */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../s573_flashpatch.h"
#define SZ 0x1000000
static int fails;
#define CHECK(c, ...) do { printf((c) ? "  ok: " : "FAIL: "); printf(__VA_ARGS__); printf("\n"); if (!(c)) fails++; } while (0)
static void sums(const uint8_t *p, uint32_t *e, uint32_t *o) { int i; *e = *o = 0; for (i = 0; i < 0x20000; i += 2) { *e += p[i]; *o += p[i + 1]; } }
static const uint8_t online[8] = { 5, 0, 0x40, 0x14, 0, 0, 0, 0 };
static const uint8_t unlock[12] = { 1, 0, 0x42, 0x38, 8, 0, 0xe0, 3, 1, 0, 0x42, 0x30 };
/* the places as tools/eam_song_filter_emu.py printed them, the unlock test first */
static const struct { const char *what, *sav[2]; int n; uint32_t at[6], cass; } V[] = {
    { "drummania 10thMIX",             { "drmn10m.sav", 0 },               6, { 0x0b29f4, 0x140f4c, 0x14116c, 0x14d328, 0x14d5ec, 0x14d7b0 }, 0 },
    { "GUITAR FREAKS 11thMIX",         { "gtfrk11m.sav", 0 },              6, { 0x0b2438, 0x146810, 0x146a30, 0x1536fc, 0x1539c0, 0x153b84 }, 0 },
    { "GUITAR FREAKS 10thMIX",         { "gtfrk10m.sav", "gtfrk10ma.sav" }, 4, { 0x0b5d18, 0x13f758, 0x14bf1c }, 0x15c684 },
    { "GUITAR FREAKS 10thMIX JAB",     { "gtfrk10m.sav", "gtfrk10ma.sav" }, 4, { 0x0b5d4c, 0x14012c, 0x14f358 }, 0x15d0a0 },
    { "drummania 9thMIX",              { "drmn9ma.sav", "drmn9m.sav" },     3, { 0x0b6060, 0x13a280, 0x145dd8 }, 0 },
    { "drummania 9thMIX JAB",          { "drmn9ma.sav", "drmn9m.sav" },     3, { 0x0b60a4, 0x13a2e4, 0x14881c }, 0 },
};
static const uint8_t cass_a[4] = { 0x41, 0, 2, 0x24 }, cass_b[4] = { 3, 0, 0x62, 0x10 };
static uint8_t *f, *g;
static void image(const char *what, const char *sav, int want, const uint32_t *at, uint32_t cass)
{
    uint32_t e0, o0, e1, o1;
    int i, n = 0, bad = 0, diff = 0;
    printf(" %s, %s\n", what, sav);
    memcpy(g, f, SZ);
    for (i = 0; i < SZ; i += 1024) n += s573_flashpatch_read(sav, (uint64_t)i, g + i, 1024);
    CHECK(n == want && s573_flashpatch_count(sav) == want, "all %d places changed, none across a 1 KB block (%d)", want, n);
    for (i = 0; at && i < want - (cass != 0); i++)
        if (i ? (g[at[i] + 3] != 0x10 || g[at[i] + 2] || g[at[i]] != 5) : (g[at[0]] != 2 || g[at[0] + 8])) bad++;
    CHECK(!bad, "each on-line branch is beq zero,zero,+5; the unlock test answers 0");
    if (cass) CHECK(g[cass + 0x18] == 3 && !g[cass + 0x1a] && g[cass + 0x1b] == 0x10, "the data installer takes the set's own cassette (JB)");
    for (i = 0, bad = 0; i < SZ; i += 0x20000) { sums(f + i, &e0, &o0); sums(g + i, &e1, &o1); if (e0 != e1 || o0 != o1) bad++; }
    CHECK(!bad, "both chip sums of all 128 blocks are unchanged (the boot check, 0x803029c0; %d differ)", bad);
    for (i = 0; i < SZ; i++) diff += f[i] != g[i];
    CHECK(diff && diff <= 4 * (want - 1) + 2, "%d bytes changed in 16 MB", diff);
    for (i = 0, n = 0; i < SZ; i += 1024) n += s573_flashpatch_read(sav, (uint64_t)i, g + i, 1024);
    CHECK(n == 0, "a block served twice is not changed again");
    for (i = 0; i < SZ; i += 16384) s573_flashpatch_write(sav, (uint64_t)i, g + i, 16384);
    CHECK(!memcmp(f, g, SZ), "written back (16 KB pieces): the file is byte for byte the original");
}
int main(int c, char **v)
{
    uint32_t x = 1;
    int i, k, s, n;
    f = malloc(SZ); g = malloc(SZ);
    if (c > 2) {
        FILE *q = fopen(v[2], "rb");
        if (!q || fread(f, 1, SZ, q) != SZ) { puts("cannot read the image"); return 2; }
        fclose(q);
        image("a real image", v[1], s573_flashpatch_count(v[1]), 0, 0);
        printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS (s573_flashpatch, real image)\n", fails);
        return fails != 0;
    }
    for (i = 0; i < (int)(sizeof V / sizeof V[0]); i++) {
        for (k = 0; k < SZ; k++) { x = x * 1103515245u + 12345u; f[k] = (uint8_t)(x >> 16); }
        for (k = 0; k < V[i].n - (V[i].cass != 0); k++) memcpy(f + V[i].at[k], k ? online : unlock, k ? sizeof online : sizeof unlock);
        if (V[i].cass) { memcpy(f + V[i].cass, cass_a, 4); memcpy(f + V[i].cass + 0x18, cass_b, 4); }
        for (s = 0; s < 2 && V[i].sav[s]; s++) image(V[i].what, V[i].sav[s], V[i].n, V[i].at, V[i].cass);
    }
    memcpy(g, f, SZ);
    for (i = 0, n = 0; i < SZ; i += 1024) n += s573_flashpatch_read("ddr4m.sav", (uint64_t)i, g + i, 1024);
    CHECK(n == 0 && !memcmp(f, g, SZ), "another title's image is not touched");
    g[0x13a2e4] ^= 1;
    CHECK(s573_flashpatch_read("drmn9m.sav", 0x13a000, g + 0x13a000, 1024) == 0, "a place with other bytes in it (another version) is left alone");
    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS (s573_flashpatch)\n", fails);
    return fails != 0;
}
