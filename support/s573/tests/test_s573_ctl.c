/* Host test for s573_ctl.c: the trailer check, the layout rule (a second writing
 * of rtl/emu.sv ctl_profile), and the name lists against the core's own "J1,"
 * list in rtl/emu.sv -- the names are only right while the positions agree.
 *   ./test_ctl [path/to/rtl/emu.sv]      (default ../../../rtl/emu.sv) */
#include "../s573_ctl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int unhex(const char *h, uint8_t *out)
{
    int n = 0;
    while (h[0] && h[1]) { unsigned v; sscanf(h, "%2x", &v); out[n++] = (uint8_t)v; h += 2; }
    return n;
}

/* entry `idx` of a comma list, like Main's substrcpy() */
static int entry(const char *list, int idx, char *out, size_t n)
{
    int i = 0; size_t k = 0;
    out[0] = 0;
    for (; *list; list++) {
        if (*list == ',') { if (i == idx) break; i++; continue; }
        if (i == idx && k + 1 < n) { out[k++] = *list; out[k] = 0; }
    }
    return i >= idx && (out[0] || i > idx);
}
static int count(const char *list) { int c = 1; for (; *list; list++) c += *list == ','; return c; }

int main(int argc, char **argv)
{
    uint8_t b[64];
    int n, osd, t;

    /* ---- trailers, as tools/s573_stage.py writes them ---- */
    n = unhex("5335373343020023", b);
    CHECK(n == 8 && s573_ctl_trailer_profile(b, 8) == S573_CTL_DM, "DrumMania trailer");
    unhex("5335373343030220", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == S573_CTL_GF, "Guitar Freaks trailer");
    unhex("5335373343010020", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == S573_CTL_SOLO, "DDR Solo trailer");
    unhex("53353733430081a0", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == S573_CTL_DDR, "DDR trailer with the card reader bit");
    /* at the END of a longer file (a .cas pack is game .u6 + install .u6 + install .u1) */
    memset(b, 0xa5, sizeof b); unhex("5335373343020023", b + 56);
    CHECK(s573_ctl_trailer_profile(b, 64) == S573_CTL_DM, "trailer after a pack");
    CHECK(s573_ctl_trailer_profile(b, 63) == -1, "one byte short is not a trailer");
    /* not a trailer */
    unhex("0112345678abcdef", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == -1, "a bare 8-byte .u6 serial");
    unhex("5335373343020022", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == -1, "bad checksum");
    unhex("5335373342020022", b);
    CHECK(s573_ctl_trailer_profile(b, 8) == -1, "wrong tag");
    CHECK(s573_ctl_trailer_profile(b, 7) == -1, "short file");
    CHECK(s573_ctl_trailer_profile(NULL, 0) == -1, "no file");

    /* ---- the rule: rtl/emu.sv
     *   ctl_osd_m1  = ctl_osd - 3'd1;
     *   ctl_profile = (ctl_osd != 0) ? ctl_osd_m1[1:0]
     *               : (trl_valid && trl_profile < 8'd4) ? trl_profile[1:0] : 2'd0;  */
    for (osd = 0; osd < 8; osd++)
        for (t = -1; t < 256; t++) {
            int want = osd ? ((osd - 1) & 3) : (t >= 0 && t < 4) ? (t & 3) : 0;
            int got = s573_ctl_resolve((unsigned)osd, t);
            if (got != want) { CHECK(0, "resolve(osd %d, trailer %d) = %d, fabric %d", osd, t, got, want); break; }
        }
    CHECK(s573_ctl_resolve(0, -1) == S573_CTL_DDR, "Auto, no trailer -> DDR");
    CHECK(s573_ctl_resolve(0, S573_CTL_DM) == S573_CTL_DM, "Auto follows the launcher");
    CHECK(s573_ctl_resolve(1, S573_CTL_DM) == S573_CTL_DDR, "OSD DDR beats the launcher");
    CHECK(s573_ctl_resolve(3, -1) == S573_CTL_DM, "OSD DrumMania");
    CHECK(s573_ctl_resolve(4, S573_CTL_SOLO) == S573_CTL_GF, "OSD Guitar Freaks");
    CHECK(s573_ctl_resolve(0, 7) == S573_CTL_DDR, "unknown trailer profile -> DDR");

    /* ---- names ---- */
    CHECK(s573_ctl_buttons(S573_CTL_DDR) == NULL && s573_ctl_buttons(S573_CTL_SOLO) == NULL,
          "DDR layouts use the core's own list");
    CHECK(!*s573_ctl_map_suffix(S573_CTL_DDR) && !*s573_ctl_map_suffix(S573_CTL_SOLO),
          "DDR layouts keep their map file names");
    CHECK(*s573_ctl_map_suffix(S573_CTL_DM) && *s573_ctl_map_suffix(S573_CTL_GF)
          && strcmp(s573_ctl_map_suffix(S573_CTL_DM), s573_ctl_map_suffix(S573_CTL_GF)),
          "drum and guitar layouts each have their own map file");
    for (t = 0; t < 4; t++) {
        CHECK(s573_ctl_dir_name(S573_CTL_DDR, t) == NULL && s573_ctl_dir_name(S573_CTL_SOLO, t) == NULL,
              "DDR directions are Main's");
        CHECK(s573_ctl_dir_name(S573_CTL_DM, t) && strlen(s573_ctl_dir_name(S573_CTL_DM, t)) <= 22, "drum dir %d", t);
        CHECK(s573_ctl_dir_name(S573_CTL_GF, t) && strlen(s573_ctl_dir_name(S573_CTL_GF, t)) <= 22, "guitar dir %d", t);
    }
    CHECK(s573_ctl_dir_name(S573_CTL_DM, 4) == NULL && s573_ctl_dir_name(S573_CTL_DM, -1) == NULL, "only four directions");
    /* the lines the fabric drives: LEFT High Tom, RIGHT Low Tom, UP Hi-Hat, DOWN Snare */
    CHECK(!strcmp(s573_ctl_dir_name(S573_CTL_DM, 0), "LOW TOM") && !strcmp(s573_ctl_dir_name(S573_CTL_DM, 1), "HIGH TOM")
          && !strcmp(s573_ctl_dir_name(S573_CTL_DM, 2), "SNARE") && !strcmp(s573_ctl_dir_name(S573_CTL_DM, 3), "HI-HAT"),
          "drum directions");

    /* ---- against the core's own J1 list ---- */
    {
        const char *path = argc > 1 ? argv[1] : "../../../rtl/emu.sv";
        FILE *f = fopen(path, "r");
        static char line[2048], j1[2048];
        j1[0] = 0;
        CHECK(f != NULL, "cannot open %s", path);
        while (f && fgets(line, sizeof line, f)) {
            char *p = strstr(line, "\"J1,");
            if (p) { char *e; p += 4; e = strstr(p, ";\""); if (e) { *e = 0; strcpy(j1, p); } break; }
        }
        if (f) fclose(f);
        CHECK(j1[0], "no \"J1,...;\" line in %s", path);
        if (j1[0]) {
            int prof, i, cn = count(j1);
            for (prof = S573_CTL_DM; prof <= S573_CTL_GF; prof++) {
                const char *ours = s573_ctl_buttons(prof);
                int on = count(ours), kept = 0;
                CHECK(on <= cn, "%s: %d names, the core has %d", s573_ctl_name(prof), on, cn);
                for (i = 0; i < on; i++) {
                    char a[64], c[64];
                    entry(ours, i, a, sizeof a); entry(j1, i, c, sizeof c);
                    CHECK(a[0] && strlen(a) < 32, "%s: name %d empty or too long for joy_bnames[32]", s573_ctl_name(prof), i);
                    /* positions 0..3 are the layout's own; "-" drops one; every other
                     * name must be the core's name for that same joystick bit */
                    if (i < 4 || !strcmp(a, "-")) continue;
                    CHECK(!strcmp(a, c), "%s: position %d is \"%s\" but the core's is \"%s\"", s573_ctl_name(prof), i, a, c);
                    kept++;
                }
                CHECK(kept >= 5, "%s: Coin/Start/Service/Test/Pause must all be there (%d)", s573_ctl_name(prof), kept);
            }
        }
    }

    if (fails) { printf("test_s573_ctl: %d FAILED\n", fails); return 1; }
    printf("test_s573_ctl: all passed\n");
    return 0;
}
