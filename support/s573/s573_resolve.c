/*
 * s573_resolve.c - launch-time resolver (see s573_resolve.h).
 *
 * Every recipe here is the C twin of one in tools/s573_stage.py, and the host
 * test (support/s573/tests/test_s573_resolve.py) holds the two byte-equal over
 * every title, so a change to one without the other goes RED:
 *   rom    a ROM as dumped (+ the per-title trailer), size-checked for a cassette chip
 *   zs01   a ZS01 dump, checked, zero-padded 140 -> 4116 (the core infers the chip
 *          from the .u1 size; make_zs01)
 *   cas    [game .u6 8][install .u6 8][install .u1, re-tied to the core's
 *          board (remarry)] + trailer (make_cas)
 *   fill   one byte repeated (make "fill")
 *   flash  29F016A ROMs interleaved into the onboard flash image (make_flash)
 *   chd    the disc CHD itself, found by its header SHA1 (copy_chd copies it)
 *   mode1  the stager rebuilds a MODE1/2048 CHD as raw 2352-byte sectors + cue
 *          (make_mode1); here the CHD is used as it is and Main's CD read path
 *          makes each raw sector as it is read (s573_mode1_head, the same recipe)
 *   sav    real zero bytes, an upgrade title's first 16 MB from its flash ROMs
 *          (make_sav)
 * A ROM is looked for where MAME looks (the set, its parents, the ROM's own set,
 * sys573, k573mcr) and then in the zips of the set's other versions (zip_sets);
 * with none there, a ROM that is one of MAME's stand-ins (s573_stage.py STANDINS:
 * the placeholder cassette serials, the install-header flash ROMs) is built from
 * the table (standin_get), exactly as the stager's Sources.rom does.
 */
#include "s573_resolve.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "miniz.h"
#include <libchdr/chd.h>

/* ---------------------------------------------------------------- the table */
enum { MK_ROM, MK_ZS01, MK_CAS, MK_FILL, MK_FLASH, MK_CHD, MK_MODE1, MK_SAV };

typedef struct { const char *set, *name; uint32_t crc, size; } s573_rom_t;
typedef struct { uint32_t base; int lane; int rom; } s573_part_t;
typedef struct {
    const char *file;
    int make;
    int rom, ds2401, game_u6, install_u6, install_u1;
    int chip_len;
    const uint8_t *trailer;
    int trailer_len;
    int fill;
    uint32_t size, seed_size;
    const s573_part_t *parts;
    int nparts;
    const char *disc, *sha1, *bin;
} s573_file_t;
typedef struct { uint32_t at; uint16_t len; const uint8_t *b; } s573_run_t;
typedef struct { int rom; uint8_t fill; const s573_run_t *run; int nrun; } s573_standin_t;
typedef struct {
    const char *set; const char *parent[2]; const s573_file_t *files; int nfiles; int ddrsbm;
    const char *const *sib; int nsib;   /* the set's other versions (same top parent) */
} s573_title_t;

#include "s573_titles.inc"

#define ZS01_RAW 140
#define ZS01_PAD 4116
static const uint8_t ZS01_RTR[4] = { 0x5A, 0x53, 0x00, 0x01 };
static const uint8_t ZS01_CMD_KEY[8] = { 0xED, 0x68, 0x50, 0x4B, 0xC6, 0x44, 0x48, 0x3E };

#define CD_FRAME 2448           /* a CHD CD frame: 2352 sector + 96 subcode */
#define CD_SECTOR 2352
#define CD_DATA 2048

#ifdef S573_RS_MUT_NO_PARENT    /* test mutation: MAME's parent lookup left out */
#define NPARENT 0
#else
#define NPARENT 2
#endif

static void fail(s573_rs_t *e, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->err, sizeof e->err, fmt, ap);
    va_end(ap);
}

static void note(s573_rs_t *e, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->log, sizeof e->log, fmt, ap);
    va_end(ap);
}

static int is_file(const char *p)
{
    struct stat st;
    return !stat(p, &st) && S_ISREG(st.st_mode);
}

static int is_dir(const char *p)
{
    struct stat st;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}

/* ------------------------------------------------------------- title lookup */
int s573_rs_title(const char *const *names, int n)
{
    int best = -1, best_n = 0, tie = 0;
    for (int t = 0; t < S573_NTITLES; t++) {
        int hits = 0;
        for (int i = 0; i < n; i++)
            for (int f = 0; f < s573_titles[t].nfiles; f++)
                if (names[i] && !strcmp(names[i], s573_titles[t].files[f].file)) { hits++; break; }
        if (hits > best_n) { best = t; best_n = hits; tie = 0; }
        else if (hits && hits == best_n) tie = 1;
    }
    return (best >= 0 && !tie) ? best : -1;
}

const char *s573_rs_title_set(int title)
{
    return (title >= 0 && title < S573_NTITLES) ? s573_titles[title].set : "";
}

int s573_rs_title_ddrsbm(int title)
{
    return (title >= 0 && title < S573_NTITLES) ? s573_titles[title].ddrsbm : 0;
}

static const s573_file_t *find_file(int title, const char *name)
{
    if (title < 0 || title >= S573_NTITLES) return NULL;
    for (int f = 0; f < s573_titles[title].nfiles; f++)
        if (!strcmp(s573_titles[title].files[f].file, name)) return &s573_titles[title].files[f];
    return NULL;
}

/* -------------------------------------------------------------- the folders */
/* The games folder and every folder directly inside it: a user who drops a whole
 * MAME roms folder (or a "Dance Dance Revolution" sub-folder) in is still found. */
#define MAX_ROOTS 256
typedef struct { int n; char *dir[MAX_ROOTS]; } roots_t;

static void roots_free(roots_t *r)
{
    for (int i = 0; i < r->n; i++) free(r->dir[i]);
    r->n = 0;
}

static void roots_get(const s573_rs_t *e, roots_t *r)
{
    DIR *d;
    struct dirent *de;
    r->n = 0;
    r->dir[r->n++] = strdup(e->games);
    if (!(d = opendir(e->games))) return;
    while ((de = readdir(d)) && r->n < MAX_ROOTS) {
        char p[2048];
        if (de->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", e->games, de->d_name);
        if (is_dir(p)) r->dir[r->n++] = strdup(p);
    }
    closedir(d);
}

/* The sets whose zips may hold a ROM of `title`: MAME's order (the set, its
 * parents, the ROM's own set, sys573, k573mcr), then the set's other versions --
 * a ROM is taken by CRC32 + size, so a sibling clone's copy is the same bytes
 * (2026-12-12: a user with drmn9m.zip but no drmn9ma.zip, whose JAA launcher
 * failed on gcd09jaa.u1 though drmn9m.zip held it). `nmame` = how many are MAME's. */
#define MAX_SETS (6 + S573_MAX_SIB)
static int zip_sets(int title, const char *owner, const char **out, int *nmame)
{
    const s573_title_t *t = &s573_titles[title];
    int n = 0, nc = 0;
    const char *c[MAX_SETS];
    c[nc++] = t->set;
    c[nc++] = NPARENT > 0 ? t->parent[0] : NULL;
    c[nc++] = NPARENT > 1 ? t->parent[1] : NULL;
    c[nc++] = owner;
    c[nc++] = "sys573";
    c[nc++] = "k573mcr";
#ifndef S573_RS_MUT_NO_SIBLING      /* test mutation: the other versions' zips left out */
    for (int i = 0; i < t->nsib && nc < MAX_SETS; i++) c[nc++] = t->sib[i];
#endif
    for (int i = 0; i < nc; i++) {
        if (i == 6 && nmame) *nmame = n;
        int dup = 0;
        if (!c[i]) continue;
        for (int j = 0; j < n; j++) if (!strcmp(out[j], c[i])) dup = 1;
        if (!dup) out[n++] = c[i];
    }
    if (nmame && nc <= 6) *nmame = n;
    return n;
}

/* A ROM by CRC32 + size from the zips of the named sets. miniz checks the
 * member's CRC32 as it extracts, so a damaged zip cannot slip through. */
static uint8_t *rom_from_zips(s573_rs_t *e, int title, const char *owner, uint32_t crc, uint32_t size,
                              const char *name, char *where, size_t wn)
{
    const char *sets[MAX_SETS];
    int nm = 0, ns = zip_sets(title, owner, sets, &nm);
    roots_t r;
    uint8_t *data = NULL;
    roots_get(e, &r);
    for (int s = 0; s < ns && !data; s++) {
        for (int i = 0; i < r.n && !data; i++) {
            char zp[2048];
            mz_zip_archive z;
            snprintf(zp, sizeof zp, "%s/%s.zip", r.dir[i], sets[s]);
            if (!is_file(zp)) continue;
            memset(&z, 0, sizeof z);
            if (!mz_zip_reader_init_file(&z, zp, 0)) continue;
            for (mz_uint k = 0; k < mz_zip_reader_get_num_files(&z) && !data; k++) {
                mz_zip_archive_file_stat st;
                size_t got = 0;
                if (!mz_zip_reader_file_stat(&z, k, &st) || st.m_is_directory) continue;
                if (st.m_crc32 != crc || st.m_uncomp_size != size) continue;
                data = (uint8_t *)mz_zip_reader_extract_to_heap(&z, k, &got, 0);
                if (data && got != size) { mz_free(data); data = NULL; }
                if (data && where) snprintf(where, wn, "%s", zp);
            }
            mz_zip_reader_end(&z);
        }
    }
    roots_free(&r);
    if (!data) {
        char list[400] = "";
        for (int s = 0; s < nm; s++) {
            size_t l = strlen(list);
            snprintf(list + l, sizeof list - l, "%s%s.zip", s ? ", " : "", sets[s]);
        }
        if (ns > nm) {
            size_t l = strlen(list);
            snprintf(list + l, sizeof list - l, " or another version's zip (");
            for (int s = nm; s < ns; s++) {
                l = strlen(list);
                snprintf(list + l, sizeof list - l, "%s%s", s > nm ? ", " : "", sets[s]);
            }
            l = strlen(list);
            snprintf(list + l, sizeof list - l, ")");
        }
        fail(e, "%s (CRC %08x) is not in %s", name, (unsigned)crc, list);
    }
    return data;
}

/* How the item being made got its ROMs, for its note (s573_rs_item). */
#define HOW_DUMP    1           /* a ZS01 serial read out of its dump (serial_get) */
#define HOW_STANDIN 2           /* one of MAME's stand-ins, built (standin_get)    */
static int made_how;
static char standin_names[160];

/* MAME's stand-in for ROM `idx` (s573_stage.py STANDINS, copied into
 * s573_titles.inc by tools/gen_s573_resolve.py, which checks each against the
 * table's CRC32 and SHA1): NULL if it has none. The bytes are checked again here
 * against the table's CRC32, so only what MAME's ROM table lists comes out. */
static uint8_t *standin_get(int idx)
{
#ifdef S573_RS_MUT_NO_STANDIN       /* test mutation: no stand-ins */
    (void)idx;
    return NULL;
#else
    const s573_rom_t *r = &s573_roms[idx];
    for (int i = 0; i < S573_NSTANDINS; i++) {
        const s573_standin_t *s = &s573_standins[i];
        uint8_t *d;
        if (s->rom != idx) continue;
        if (!(d = (uint8_t *)malloc(r->size ? r->size : 1))) return NULL;
        memset(d, s->fill, r->size);
        for (int k = 0; k < s->nrun; k++)
            if (s->run[k].at + (uint32_t)s->run[k].len <= r->size) memcpy(d + s->run[k].at, s->run[k].b, s->run[k].len);
        if ((uint32_t)mz_crc32(MZ_CRC32_INIT, d, r->size) != r->crc) { free(d); return NULL; }
        if (!strstr(standin_names, r->name)) {
            size_t l = strlen(standin_names);
            snprintf(standin_names + l, sizeof standin_names - l, "%s%s", l ? ", " : "", r->name);
        }
        made_how |= HOW_STANDIN;
        return d;
    }
    return NULL;
#endif
}

static uint8_t *rom_get_x(s573_rs_t *e, int title, int idx, int standin)
{
    const s573_rom_t *r = &s573_roms[idx];
    uint8_t *d = rom_from_zips(e, title, r->set, r->crc, r->size, r->name, NULL, 0);
    /* rom_from_zips copies MAME's malloc'd heap block; hand back plain malloc
     * memory so callers free() it the same way whatever made it */
    if (d) {
        uint8_t *c = (uint8_t *)malloc(r->size ? r->size : 1);
        if (c) memcpy(c, d, r->size);
        mz_free(d);
        d = c;
    } else if (standin && (d = standin_get(idx))) {
        e->err[0] = 0;
    }
    return d;
}

static uint8_t *rom_get(s573_rs_t *e, int title, int idx) { return rom_get_x(e, title, idx, 1); }

/* ------------------------------------------------- a cassette's DS2401 serial */
/* MAME ships each cassette's DS2401 serial as an 8-byte .u6 of its own, and its
 * sets do not all carry the same ones: they are BAD_DUMP stand-ins (three distinct
 * values across illegalmp3's whole collection, one of them in 75 sets), and on
 * 2026-12-12 a user's DrumMania 2nd Mix set had the ZS01 dump gn912ja.u1 but not
 * MAME's gn912ja.u6 (CRC ce84419e) -- Cassette Error. A ZS01 dump carries its
 * serial itself: at byte 68, in the order the chip sends it (family 0x01, 48-bit
 * serial, CRC-8), the .u6 being those 8 bytes reversed -- every ZS01 .u1 in the
 * collection, 53 of 53 (the make_zs01 check below has always looked for it there,
 * among other places). So a serial the zips lack is read out of the ZS01 dump of
 * the same title, and only if those bytes are a well-formed record (family 0x01,
 * its own CRC-8). An install cassette's serial (X76F041/X76F100) is not in any
 * dump and cannot be recovered this way. tools/s573_stage.py serial() is the twin. */
#define ZS01_SERIAL_AT 68

static uint8_t ds2401_crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    for (int i = 0; i < n; i++) {
        uint8_t x = p[i];
        for (int b = 0; b < 8; b++) {
            uint8_t mix = (c ^ x) & 1;
            c >>= 1;
            if (mix) c ^= 0x8C;
            x >>= 1;
        }
    }
    return c;
}

/* A serial: from the zips, else out of the title's ZS01 dump, else MAME's stand-in. */
static uint8_t *serial_get(s573_rs_t *e, int title, int idx)
{
    uint8_t *d = rom_get_x(e, title, idx, 0);
    char err[sizeof e->err];
    if (d) return d;
#ifdef S573_RS_MUT_NO_SERIAL        /* test mutation: no serial out of the dump */
    return rom_get(e, title, idx);
#endif
    if (s573_roms[idx].size != 8) return rom_get(e, title, idx);
    snprintf(err, sizeof err, "%s", e->err);
    for (int i = 0; i < s573_titles[title].nfiles; i++) {
        const s573_file_t *z = &s573_titles[title].files[i];
        const uint8_t *rec;
        uint8_t *u1, *s;
        if (z->make != MK_ZS01 || z->ds2401 != idx) continue;
        if (!(u1 = rom_get(e, title, z->rom))) break;
        rec = u1 + ZS01_SERIAL_AT;
        if (s573_roms[z->rom].size == ZS01_RAW && !memcmp(u1, ZS01_RTR, 4) && !memcmp(u1 + 4, ZS01_CMD_KEY, 8)
            && rec[0] == 0x01 && ds2401_crc8(rec, 7) == rec[7] && (s = (uint8_t *)malloc(8))) {
            for (int k = 0; k < 8; k++) s[k] = rec[7 - k];
            free(u1);
            e->err[0] = 0;
            made_how |= HOW_DUMP;
            return s;
        }
        free(u1);
        break;
    }
    snprintf(e->err, sizeof e->err, "%s", err);
    return rom_get(e, title, idx);
}

int s573_rs_rom(s573_rs_t *e, int title, uint32_t crc, uint32_t size, uint8_t **buf)
{
    uint8_t *d;
    *buf = NULL;
    if (title < 0 || title >= S573_NTITLES) return 0;
    d = rom_from_zips(e, title, NULL, crc, size, "ROM", NULL, 0);
    if (!d) return 0;
    *buf = (uint8_t *)malloc(size);
    if (*buf) memcpy(*buf, d, size);
    mz_free(d);
    return *buf != NULL;
}

uint32_t s573_rs_reader_crc(void) { return s573_reader_rom.crc; }
uint32_t s573_rs_reader_size(void) { return s573_reader_rom.size; }

/* ------------------------------------------------------------------- discs */
/* the SHA1 MAME's DISK_IMAGE lists: the header's data+metadata SHA1 field */
static int chd_sha1(const char *path, char hex[41])
{
    uint8_t h[124];
    FILE *f = fopen(path, "rb");
    size_t n;
    uint32_t ver;
    int at;
    if (!f) return 0;
    n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n < sizeof h || memcmp(h, "MComprHD", 8)) return 0;
    ver = ((uint32_t)h[12] << 24) | ((uint32_t)h[13] << 16) | ((uint32_t)h[14] << 8) | h[15];
    at = ver == 3 ? 0x50 : ver == 4 ? 0x30 : ver == 5 ? 0x54 : -1;
    if (at < 0) return 0;
    for (int i = 0; i < 20; i++) sprintf(hex + 2 * i, "%02x", h[at + i]);
    hex[40] = 0;
    return 1;
}

static int chd_match(const char *path, const char *sha1)
{
    char hex[41];
    return chd_sha1(path, hex) && !strcasecmp(hex, sha1);
}

/* In each root: <set>/<disc>.chd, then any CHD in <set>/ with the right SHA1,
 * for the set and then its parents; last, <disc>.chd in the root itself. */
/* When a title's disc is missing: which OTHER titles' discs are in its set and parent
 * folders, so the message can say "you have the other version's disc". 2026-12-12: a
 * tester's DrumMania 7th Mix power-up launcher (drmn7m, disc c07jca02) found no disc;
 * MAME keeps all four 7th Mix discs in pcnfrk7m/, and power-up (JBA) and the original
 * (drmn7ma, JAA: c07jaa02) are easy to mix up. Appends to `msg`. */
static void disc_hint(const roots_t *r, const char *const *sets, int ns, int title, char *msg, size_t mn)
{
#ifdef S573_RS_MUT_NO_DISC_HINT     /* test mutation: no hint */
    (void)r; (void)sets; (void)ns; (void)title; (void)msg; (void)mn;
    return;
#else
    int n = 0;
    for (int s = 0; s < ns; s++) {
        if (!sets[s]) continue;
        for (int i = 0; i < r->n; i++) {
            char dir[2048], p[2560], hex[41];
            DIR *d;
            struct dirent *de;
            snprintf(dir, sizeof dir, "%s/%s", r->dir[i], sets[s]);
            if (!(d = opendir(dir))) continue;
            while ((de = readdir(d))) {
                size_t l = strlen(de->d_name);
                if (de->d_name[0] == '.' || l < 4 || strcasecmp(de->d_name + l - 4, ".chd")) continue;
                snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
                if (!chd_sha1(p, hex)) continue;
                for (int t = 0; t < S573_NTITLES; t++) {
                    int hit = 0;
                    if (t == title) continue;
                    for (int k = 0; k < s573_titles[t].nfiles && !hit; k++) {
                        const s573_file_t *g = &s573_titles[t].files[k];
                        hit = (g->make == MK_CHD || g->make == MK_MODE1) && !strcmp(g->sha1, hex)
                              && !strstr(g->file, "_eamuse.");   /* song data, not another version */
                    }
                    if (hit) {
                        size_t m = strlen(msg);
                        snprintf(msg + m, mn - m, "%s%s/%s is %s's disc", n ? "; " : " -- found instead: ",
                                 sets[s], de->d_name, s573_titles[t].set);
                        n++;
                        break;
                    }
                }
            }
            closedir(d);
        }
    }
    if (n) {
        size_t m = strlen(msg);
        snprintf(msg + m, mn - m, " (a different version of the game: use its launcher, or get this one's disc)");
    }
#endif
}

/* When a title's disc is missing but a file with its NAME is there: say so, with that
 * file's SHA1 -- "is not in drmn7m/" read as "the file is missing" to a user whose
 * drmn7m/ did hold a c07jca02.chd (2026-12-12). Appends to `msg`. */
static void disc_namesake(const char *games, const roots_t *r, const char *const *sets, int ns,
                          const s573_file_t *f, char *msg, size_t mn)
{
#ifdef S573_RS_MUT_NO_NAMESAKE      /* test mutation: no note */
    (void)games; (void)r; (void)sets; (void)ns; (void)f; (void)msg; (void)mn;
    return;
#else
    /* the set and parent folders first, then the disc's name loose in any root */
    int said = 0;
    size_t gl = strlen(games);
    for (int s = 0; s <= ns && !said; s++) {
        if (s < ns && !sets[s]) continue;
        for (int i = 0; i < r->n && !said; i++) {
            char p[2560], hex[41];
            const char *rel;
            size_t m;
            if (s < ns) snprintf(p, sizeof p, "%s/%s/%s.chd", r->dir[i], sets[s], f->disc);
            else snprintf(p, sizeof p, "%s/%s.chd", r->dir[i], f->disc);
            if (!is_file(p)) continue;
            rel = (!strncmp(p, games, gl) && p[gl] == '/') ? p + gl + 1 : p;
            m = strlen(msg);
            if (chd_sha1(p, hex))
                snprintf(msg + m, mn - m, " -- %s is there, but it is not MAME's %s: its SHA1 is %.12s..., "
                         "a different dump or version", rel, f->disc, hex);
            else
                snprintf(msg + m, mn - m, " -- %s is there, but it is not a CHD (v3-v5) this can read", rel);
            said = 1;
        }
    }
#endif
}

static int find_disc(s573_rs_t *e, int title, const s573_file_t *f, char *out, size_t outn)
{
    const s573_title_t *t = &s573_titles[title];
    const char *sets[3] = { t->set, NPARENT > 0 ? t->parent[0] : NULL, NPARENT > 1 ? t->parent[1] : NULL };
    roots_t r;
    int found = 0;
    roots_get(e, &r);
    for (int s = 0; s < 3 && !found; s++) {
        if (!sets[s]) continue;
        for (int i = 0; i < r.n && !found; i++) {
            char dir[2048], p[2560];
            DIR *d;
            struct dirent *de;
            snprintf(dir, sizeof dir, "%s/%s", r.dir[i], sets[s]);
            if (!is_dir(dir)) continue;
            snprintf(p, sizeof p, "%s/%s.chd", dir, f->disc);
            if (is_file(p) && chd_match(p, f->sha1)) { snprintf(out, outn, "%s", p); found = 1; break; }
            if (!(d = opendir(dir))) continue;
            while (!found && (de = readdir(d))) {
                size_t l = strlen(de->d_name);
                if (de->d_name[0] == '.' || l < 4 || strcasecmp(de->d_name + l - 4, ".chd")) continue;
                snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
                if (is_file(p) && chd_match(p, f->sha1)) { snprintf(out, outn, "%s", p); found = 1; }
            }
            closedir(d);
        }
    }
    for (int i = 0; i < r.n && !found; i++) {
        char p[2560];
        snprintf(p, sizeof p, "%s/%s.chd", r.dir[i], f->disc);
        if (is_file(p) && chd_match(p, f->sha1)) { snprintf(out, outn, "%s", p); found = 1; }
    }
    if (!found) {
        if (sets[1]) fail(e, "%s.chd (SHA1 %.12s...) is not in %s/ or %s/", f->disc, f->sha1, t->set, sets[1]);
        else fail(e, "%s.chd (SHA1 %.12s...) is not in %s/", f->disc, f->sha1, t->set);
        disc_namesake(e->games, &r, sets, 3, f, e->err, sizeof e->err);
        disc_hint(&r, sets, 3, title, e->err, sizeof e->err);
    }
    roots_free(&r);
    return found;
}

/* ----------------------------------------------------------------- writing */
static int write_file(s573_rs_t *e, const char *path, const uint8_t *a, size_t an,
                      const uint8_t *b, size_t bn)
{
    char tmp[2100];
    FILE *f;
    int ok;
    snprintf(tmp, sizeof tmp, "%s.part", path);
    if (!(f = fopen(tmp, "wb"))) { fail(e, "cannot write %s (%s)", tmp, strerror(errno)); return 0; }
    ok = fwrite(a, 1, an, f) == an && (!bn || fwrite(b, 1, bn, f) == bn);
    ok = !fflush(f) && ok;
    if (ok) fsync(fileno(f));
    ok = !fclose(f) && ok;
    if (!ok || rename(tmp, path)) {
        fail(e, "cannot write %s (%s)", path, strerror(errno));
        remove(tmp);
        return 0;
    }
    return 1;
}

static uint8_t *interleave(s573_rs_t *e, int title, int fill, uint32_t size, const s573_part_t *parts, int n)
{
    uint8_t *img = (uint8_t *)malloc(size);
    if (!img) { fail(e, "out of memory (%u bytes)", (unsigned)size); return NULL; }
    memset(img, fill, size);
    for (int i = 0; i < n; i++) {
        const s573_rom_t *r = &s573_roms[parts[i].rom];
        uint8_t *d = rom_get(e, title, parts[i].rom);
        uint32_t start = parts[i].base + (uint32_t)parts[i].lane;
        if (!d) { free(img); return NULL; }
        if (start + 2 * (uint64_t)r->size > size + 1) { free(d); free(img); fail(e, "%s does not fit", r->name); return NULL; }
        for (uint32_t k = 0; k < r->size; k++) img[start + 2 * k] = d[k];
        free(d);
    }
    return img;
}

/* real zero bytes, never a sparse file: saves made by extending a file with
 * truncate() were never written back by the MiSTer on exFAT (stager make_sav) */
static int make_sav(s573_rs_t *e, int title, const s573_file_t *f, const char *path)
{
    char tmp[2100];
    FILE *o;
    uint8_t *seed = NULL, *zero;
    uint32_t left = f->size, chunk = 1u << 20;
    int ok = 1;
    if (f->nparts) {
        seed = interleave(e, title, f->fill, f->seed_size, f->parts, f->nparts);
        if (!seed) return 0;
    }
    if (!(zero = (uint8_t *)calloc(1, chunk))) { free(seed); fail(e, "out of memory"); return 0; }
    snprintf(tmp, sizeof tmp, "%s.part", path);
    if (!(o = fopen(tmp, "wb"))) { free(seed); free(zero); fail(e, "cannot write %s (%s)", tmp, strerror(errno)); return 0; }
    if (seed) {
        ok = fwrite(seed, 1, f->seed_size, o) == f->seed_size;
        left -= f->seed_size;
    }
    while (ok && left) {
        uint32_t k = left < chunk ? left : chunk;
        ok = fwrite(zero, 1, k, o) == k;
        left -= k;
    }
    ok = !fflush(o) && ok;
    if (ok) fsync(fileno(o));
    ok = !fclose(o) && ok;
    free(seed);
    free(zero);
    if (!ok || rename(tmp, path)) { remove(tmp); fail(e, "cannot write %s (%s)", path, strerror(errno)); return 0; }
    return 1;
}

static uint8_t bcd(int n) { return (uint8_t)(((n / 10) << 4) | (n % 10)); }

/* A raw 2352-byte sector around the 2048 user bytes already at s+16: sync, BCD MSF
 * header for `addr` (the absolute sector number: image sector n is n + 150), mode 1,
 * EDC/ECC left as zeros -- the recipe of the dsem image proven on hardware since
 * 2026-09-13 and of the stager's make_mode1/mode1_sector. Main's CD read path calls
 * this (s573cdread.cpp) for every sector of a MODE1/2048 CHD, as it is read. */
void s573_mode1_head(uint8_t *s, int addr)
{
    memset(s, 0, 16);
    memset(s + 1, 0xFF, 10);
    s[12] = bcd(addr / (60 * 75));
    s[13] = bcd((addr / 75) % 60);
    s[14] = bcd(addr % 75);
    s[15] = 1;
    memset(s + 16 + CD_DATA, 0, CD_SECTOR - 16 - CD_DATA);
}

/* The disc's one MODE1/2048 track: its frame count, or 0 if the disc is anything
 * else (a raw 2352-byte disc, more than one track) -- -1 if it cannot be read.
 * The track list is CHT2 (CHD v5 / newer chdman) or CHTR (older, v3/v4; both of
 * the stager's MODE1 discs are v4), as the stager's Chd.tracks() reads. */
static int mode1_frames(s573_rs_t *e, chd_file *c, const char *disc)
{
    char meta[256], type[32], sub[32], pgt[32], pgs[32];
    UINT32 len = 0;
    int track, frames, pregap, postgap, ok;
    if (chd_get_metadata(c, CDROM_TRACK_METADATA2_TAG, 0, meta, sizeof meta - 1, &len, NULL, NULL) == CHDERR_NONE) {
        meta[len < sizeof meta ? len : sizeof meta - 1] = 0;
        ok = sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &track, type, sub, &frames, &pregap, pgt, pgs, &postgap) == 8;
    } else if (chd_get_metadata(c, CDROM_TRACK_METADATA_TAG, 0, meta, sizeof meta - 1, &len, NULL, NULL) == CHDERR_NONE) {
        meta[len < sizeof meta ? len : sizeof meta - 1] = 0;
        ok = sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &track, type, sub, &frames) == 4;
    } else {
        fail(e, "%s: no CD track list", disc);
        return -1;
    }
    if (!ok) { fail(e, "%s: unreadable CD track list", disc); return -1; }
    if (strcmp(type, "MODE1")
        || chd_get_metadata(c, CDROM_TRACK_METADATA2_TAG, 1, meta, sizeof meta - 1, &len, NULL, NULL) == CHDERR_NONE
        || chd_get_metadata(c, CDROM_TRACK_METADATA_TAG, 1, meta, sizeof meta - 1, &len, NULL, NULL) == CHDERR_NONE)
        return 0;
    return frames;
}

static int disc_mode1_frames(s573_rs_t *e, const char *disc, const char *chd_path)
{
    chd_file *c = NULL;
    int n;
    if (chd_open(chd_path, CHD_OPEN_READ, NULL, &c) != CHDERR_NONE) { fail(e, "cannot open %s", chd_path); return -1; }
    n = mode1_frames(e, c, disc);
    chd_close(c);
    return n;
}

/* A cassette that has been through an install holds the ID of the machine it was
 * installed on: the Digital I/O board's DS2401 record (family 0x01, serial LSB
 * first, CRC-8). MAME's dsfdct set ships a 3rd Mix cassette installed on MAME's
 * board (k573dio digital-id.bin, serial 0x123456789abc); the core's board is serial
 * 0x000000000002, so the install cassette is re-tied to it -- the stager's
 * remarry(), confirmed on the SuperStation One 2026-11-06. Every occurrence, as
 * Python's bytes.replace does. */
static const uint8_t MAME_DIO_ID[8] = { 0x01, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0x3D };
static const uint8_t CORE_DIO_ID[8] = { 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x53 };

static void remarry(uint8_t *p, size_t n)
{
    size_t i = 0;
    while (i + 8 <= n) {
        if (!memcmp(p + i, MAME_DIO_ID, 8)) { memcpy(p + i, CORE_DIO_ID, 8); i += 8; }
        else i++;
    }
}

/* ------------------------------------------------------------------ an item */
int s573_rs_item(s573_rs_t *e, int title, const char *name, char *out, size_t outn)
{
    const s573_file_t *f;
    char staged[2048], made[2048];
    uint8_t *a = NULL, *b = NULL, *c = NULL;
    int ok = 0;

    e->err[0] = e->log[0] = 0;
    made_how = 0;
    standin_names[0] = 0;
    if (!name || !*name || strchr(name, '/')) return 0;     /* not ours */
    snprintf(staged, sizeof staged, "%s/%s", e->games, name);
#ifndef S573_RS_MUT_STAGED_LOSES
    if (is_file(staged)) return 0;                          /* staged: used as it is */
#endif
    if (!(f = find_file(title, name))) return 0;            /* not a name we know */
#ifdef S573_RS_MUT_NONE
    return 0;
#endif
    mkdir(e->tmp, 0755);
    snprintf(made, sizeof made, "%s/%s", e->tmp, name);

    switch (f->make) {
    case MK_ROM:
        if (!(a = serial_get(e, title, f->rom))) break;
        if (f->chip_len && s573_roms[f->rom].size != (uint32_t)f->chip_len) {
            fail(e, "%s: %u bytes is not a %d-byte cassette dump", name, (unsigned)s573_roms[f->rom].size, f->chip_len);
            break;
        }
        ok = write_file(e, made, a, s573_roms[f->rom].size, f->trailer, (size_t)f->trailer_len);
        break;
    case MK_ZS01: {
        static uint8_t pad[ZS01_PAD];
        if (!(a = rom_get(e, title, f->rom))) break;
        if (s573_roms[f->rom].size != ZS01_RAW || memcmp(a, ZS01_RTR, 4) || memcmp(a + 4, ZS01_CMD_KEY, 8)) {
            fail(e, "%s: the cassette dump does not look like a ZS01", name);
            break;
        }
        if (f->ds2401 >= 0) {
            uint8_t rev[8];
            int hit = 0;
            if (!(b = serial_get(e, title, f->ds2401))) break;
            for (int i = 0; i < 8; i++) rev[i] = b[7 - i];
            for (int i = 28; i + 8 <= ZS01_RAW && !hit; i++) hit = !memcmp(a + i, rev, 8);
            if (!hit) { fail(e, "%s: the ZS01 dump and its DS2401 serial do not belong together", name); break; }
        }
        memset(pad, 0, sizeof pad);
        memcpy(pad, a, ZS01_RAW);
#ifdef S573_RS_MUT_NO_PAD
        ok = write_file(e, made, pad, ZS01_RAW, NULL, 0);
#else
        ok = write_file(e, made, pad, ZS01_PAD, NULL, 0);
#endif
        break;
    }
    case MK_CAS: {
        uint8_t buf[16 + 0x224 + 16];
        size_t n;
        if (!(a = serial_get(e, title, f->game_u6)) || !(b = rom_get(e, title, f->install_u6))
            || !(c = rom_get(e, title, f->install_u1))) break;
        if (s573_roms[f->game_u6].size != 8 || s573_roms[f->install_u6].size != 8
            || s573_roms[f->install_u1].size != (uint32_t)f->chip_len || f->chip_len > 0x224) {
            fail(e, "%s: cassette dump sizes do not match the driver", name);
            break;
        }
        memcpy(buf, a, 8);
        memcpy(buf + 8, b, 8);
        memcpy(buf + 16, c, (size_t)f->chip_len);
        n = 16 + (size_t)f->chip_len;
#ifndef S573_RS_MUT_NO_REMARRY
        remarry(buf + 16, (size_t)f->chip_len);
#endif
        ok = write_file(e, made, buf, n, f->trailer, (size_t)f->trailer_len);
        break;
    }
    case MK_FILL:
        if (!(a = (uint8_t *)malloc(f->size))) { fail(e, "out of memory"); break; }
        memset(a, f->fill, f->size);
        ok = write_file(e, made, a, f->size, NULL, 0);
        break;
    case MK_FLASH:
        if (!(a = interleave(e, title, f->fill, f->size, f->parts, f->nparts))) break;
        ok = write_file(e, made, a, f->size, NULL, 0);
        break;
    case MK_CHD:
    case MK_MODE1: {
        /* The disc, where it lies. A MODE1/2048 CHD (dsem's 936eaa, dsfdct's
         * 910jca02, ddrs2k's 905aaa02) stores 2048 bytes a sector; Main's CD read
         * path builds the raw 2352-byte sector around them as each is read
         * (graft step 11, s573cdread.cpp), so nothing is built or written here.
         * A launcher that names <set>.cue (dsem, dsfdct) gets the CHD instead:
         * Main opens a disc by its extension. */
        int frames;
        if (!find_disc(e, title, f, made, sizeof made)) break;
        frames = disc_mode1_frames(e, f->disc, made);
        if (frames < 0) break;
        if (f->make == MK_MODE1 && !frames) { fail(e, "%s: expected one MODE1 track", f->disc); break; }
        note(e, frames ? "%s: the disc %s (MODE1/2048: raw sectors made as they are read)" : "%s: the disc %s", name, made);
        snprintf(out, outn, "%s", made);
        return 1;
    }
    case MK_SAV:
        if (!make_sav(e, title, f, staged)) break;
        note(e, "%s: new save (%u bytes%s%s%s%s)", name, (unsigned)f->size,
             f->nparts ? ", flash preloaded with the previous game, as MAME does" : "",
             (made_how & HOW_STANDIN) ? " -- the set has no " : "",
             (made_how & HOW_STANDIN) ? standin_names : "",
             (made_how & HOW_STANDIN) ? ": MAME's stand-in used" : "");
        snprintf(out, outn, "%s", staged);
        return 1;
    }
    free(a); free(b); free(c);
    if (!ok) return -1;
    note(e, "%s: made from the MAME set%s%s%s%s", name,
         (made_how & HOW_DUMP) ? " (the cassette's DS2401 serial read out of its ZS01 dump: the set has no .u6 with MAME's CRC)" : "",
         (made_how & HOW_STANDIN) ? " (the set has no " : "",
         (made_how & HOW_STANDIN) ? standin_names : "",
         (made_how & HOW_STANDIN) ? ": MAME's stand-in used)" : "");
    snprintf(out, outn, "%s", made);
    return 1;
}
