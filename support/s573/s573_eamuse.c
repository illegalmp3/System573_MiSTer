/* s573_eamuse.c -- see s573_eamuse.h. Released under the GNU GPL v2. */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "s573_eamuse.h"

/* MAME ksys573.cpp: the sets whose machine config lists KONAMI_573_NETWORK_PCB_UNIT and
 * the discs of their ROM_STARTs. 1 = "e-Amusement song data installer for HDD". */
static const struct { const char *name, *drive; int data; } discs[] = {
    { "gtfrk10m", "gtfrk10m", 0 }, { "gtfrk10ma", "gtfrk10m", 0 }, { "d10jaa02", "gtfrk10m", 0 }, { "d10jab01", "gtfrk10m", 0 }, { "d10jba02", "gtfrk10m", 1 },
    { "gtfrk11m", "gtfrk11m", 0 }, { "d39jaa02", "gtfrk11m", 0 },  { "d39jba02", "gtfrk11m", 1 },
    { "drmn9m",   "drmn9m",   0 }, { "drmn9ma",  "drmn9m",   0 },  { "d09jaa02", "drmn9m",   0 }, { "d09jab01", "drmn9m", 0 },   { "d09jca02", "drmn9m",   1 },
    { "drmn10m",  "drmn10m",  0 }, { "d40jaa02", "drmn10m",  0 },  { "d40jca02", "drmn10m",  1 },
};
#define SUFFIX "_eamuse"

static int find(const char *file, int *launcher_name)
{
    char stem[64];
    const char *b, *e;
    size_t n, s = strlen(SUFFIX);
    unsigned i;
    *launcher_name = 0;
    if (!file) return -1;
    b = strrchr(file, '/'); b = b ? b + 1 : file;
    e = strrchr(b, '.'); n = e ? (size_t)(e - b) : strlen(b);
    if (!n || n >= sizeof stem) return -1;
    memcpy(stem, b, n); stem[n] = 0;
    if (n > s && !strcmp(stem + n - s, SUFFIX)) { stem[n - s] = 0; *launcher_name = 1; }
    for (i = 0; i < sizeof discs / sizeof discs[0]; i++) if (!strcmp(stem, discs[i].name)) return (int)i;
    return -1;
}
const char *s573_eamuse_drive(const char *file)
{
    int l, i = find(file, &l);
    return i < 0 ? 0 : discs[i].drive;
}
int s573_eamuse_is_data_disc(const char *file)
{
    int l, i = find(file, &l);
    return i >= 0 && (l || discs[i].data);
}
int s573_eamuse_has_songs(const char *root)
{
    char p[700];
    struct dirent *e;
    struct stat st;
    DIR *d;
    int found = 0;
    snprintf(p, sizeof p, "%s/stage", root);
    if (!(d = opendir(p))) return 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] != 'i' && e->d_name[0] != 'I') continue;
        if (strlen(e->d_name) > 16) continue;
        snprintf(p, sizeof p, "%s/stage/%.16s/data_ver.bin", root, e->d_name);
#ifdef S573_EAMUSE_MUT_ANY_FOLDER
        found = 1; break;                      /* RED: an install that stopped inside its first song */
#endif
        found = stat(p, &st) == 0 && st.st_size > 0;
    }
    closedir(d);
    return found;
}
int s573_eamuse_fit(int opt, int data_disc, int songs)
{
#ifdef S573_EAMUSE_MUT_ALWAYS
    return opt != 0;                           /* RED: the slot is no longer empty for everybody else */
#endif
    return opt == S573_NPU_AUTO ? (data_disc || songs) : opt;
}
