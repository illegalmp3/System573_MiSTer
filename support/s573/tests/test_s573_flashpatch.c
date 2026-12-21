/* test_s573_flashpatch.c -- a flash image served in 1 KB blocks, as Main serves
 * slot 4: changed on the way in, original on the way back, boot checksums kept.
 * The image here is made up (the five places plus noise); tools/ has no game data.
 * With a real image: ./test_flashpatch drmn10m.sav */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../s573_flashpatch.h"
#define SZ 0x1000000
static int fails;
#define CHECK(c, ...) do { printf((c) ? "  ok: " : "FAIL: "); printf(__VA_ARGS__); printf("\n"); if (!(c)) fails++; } while (0)
static void sums(const uint8_t *p, uint32_t *e, uint32_t *o) { int i; *e = *o = 0; for (i = 0; i < 0x20000; i += 2) { *e += p[i]; *o += p[i + 1]; } }
int main(int c, char **v)
{
    static const uint32_t at[5] = { 0x140f4c, 0x14116c, 0x14d328, 0x14d5ec, 0x14d7b0 };
    static const uint8_t from[8] = { 5, 0, 0x40, 0x14, 0, 0, 0, 0 };
    uint8_t *f = malloc(SZ), *g = malloc(SZ);
    uint32_t x = 1, e0, o0, e1, o1;
    int i, n = 0, bad = 0, diff = 0;
    for (i = 0; i < SZ; i++) { x = x * 1103515245u + 12345u; f[i] = (uint8_t)(x >> 16); }
    for (i = 0; i < 5; i++) memcpy(f + at[i], from, 8);
    if (c > 1) { FILE *q = fopen(v[1], "rb"); if (!q || fread(f, 1, SZ, q) != SZ) { puts("cannot read the image"); return 2; } fclose(q); }
    memcpy(g, f, SZ);
    for (i = 0; i < SZ; i += 1024) n += s573_flashpatch_read("drmn10m.sav", (uint64_t)i, g + i, 1024);
    CHECK(n == 5 && s573_flashpatch_count("drmn10m.sav") == 5, "all 5 places changed, none across a 1 KB block (%d)", n);
    for (i = 0; i < 5; i++) if (g[at[i] + 3] != 0x10 || g[at[i] + 2] != 0) bad++;
    CHECK(!bad, "each branch is now beq zero,zero,+5");
    for (i = 0, bad = 0; i < SZ; i += 0x20000) { sums(f + i, &e0, &o0); sums(g + i, &e1, &o1); if (e0 != e1 || o0 != o1) bad++; }
    CHECK(!bad, "both chip sums of all 128 blocks are unchanged (the boot check, 0x803029c0; %d differ)", bad);
    for (i = 0; i < SZ; i++) diff += f[i] != g[i];
    CHECK(diff <= 20, "%d bytes changed in 16 MB", diff);
    for (i = 0, n = 0; i < SZ; i += 1024) n += s573_flashpatch_read("drmn10m.sav", (uint64_t)i, g + i, 1024);
    CHECK(n == 0, "a block served twice is not changed again");
    for (i = 0; i < SZ; i += 16384) s573_flashpatch_write("drmn10m.sav", (uint64_t)i, g + i, 16384);
    CHECK(!memcmp(f, g, SZ), "written back (16 KB pieces): the file is byte for byte the original");
    for (i = 0, n = 0; i < SZ; i += 1024) n += s573_flashpatch_read("ddr4m.sav", (uint64_t)i, g + i, 1024);
    CHECK(n == 0 && !memcmp(f, g, SZ), "another title's image is not touched");
    g[at[2]] ^= 1;
    CHECK(s573_flashpatch_read("drmn10m.sav", at[2] & ~1023u, g + (at[2] & ~1023u), 1024) == 0, "a place with other bytes in it (another version) is left alone");
    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS (s573_flashpatch)\n", fails);
    return fails != 0;
}
