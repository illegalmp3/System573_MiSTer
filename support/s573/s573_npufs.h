/* s573_npufs.h -- the e-Amusement network unit's hard drive, kept in a folder.
 *
 * The unit (docs/2026-12-14-e-amusement-network-unit-research.md) serves the
 * game's file requests, packet types 0x40-0x54, from a 2.5" IDE drive it formats
 * with Konami's "PythonFS". This stand-in serves them from a folder on the
 * MiSTer instead: one folder per title, filled by the game itself when it runs
 * its e-Amusement data install. Nothing of PythonFS is reproduced; only the
 * replies the game reads.
 *
 * Request and reply layouts come from the unit's own handlers in the program the
 * game uploads (GF11 GAME.DAT 0x1dbde8 -> 0x80100000; handler table built by
 * 0x801128ac(type, fn)). Every number is little-endian on the wire (the unit is
 * big-endian and swaps). The API is PS2 iomanX-shaped: iox_stat_t (0x40 bytes),
 * iox_dirent_t (stat + name[256] + a pointer), O_* flags 1/2/3, 0x100 APPEND,
 * 0x200 CREAT, 0x400 TRUNC, 0x800 EXCL (DM10 0x8011bc78 opens with 0x602).
 *
 * Pure C + POSIX file calls; no knowledge of the window or the packet queue.
 * Released under the GNU GPL v2. */
#ifndef S573_NPUFS_H
#define S573_NPUFS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NPUFS_FDS        32
#define NPUFS_REPLY_MAX  0x1100       /* the largest payload the game takes (recv 0x80074388) */
#define NPUFS_FORMAT_MAX 64

typedef struct {
    char     root[400];               /* the drive's folder, no trailing '/' */
    int      fd[NPUFS_FDS];           /* host fds; -1 = free */
    void    *dir[NPUFS_FDS];          /* DIR *, for dopen handles */
    char     cwd[256];                /* chdir, "/" relative to the root */
    int      mounted;
    char     name[NPUFS_FDS][128];    /* what each handle is, for the log */
    uint32_t rd[NPUFS_FDS], wr[NPUFS_FDS];   /* bytes per handle, logged at close */
    uint32_t ops, errors, bytes_in, bytes_out;
    /* the log: one line per request, except reads and writes (summed per file at
     * close; errors still each get a line). Drained with npufs_take_log(). */
    char     log[8192];
    int      log_len, log_lost;
    int      verbose;                 /* 1: keep the log */
} npufs_t;

void npufs_init(npufs_t *f, const char *root);
void npufs_close_all(npufs_t *f);

/* One request. `type` 0x37 or 0x40-0x54, `pl` its payload (len bytes).
 * Writes the reply payload to `rep` (NPUFS_REPLY_MAX) and returns its length,
 * or -1 if the type is not one of these (the caller answers it). */
int npufs_request(npufs_t *f, uint8_t type, const uint8_t *pl, int len, uint8_t *rep);

/* the format a drive was given (the game's ebfs_format() arguments), for the
 * devctl the game reads back (DM10 0x80055ec8). 0 if the drive has none. */
int npufs_format_args(npufs_t *f, uint32_t *w, int max_words);

/* the log lines since the last call ("" if none); the buffer is the caller's to
 * print before the next request */
const char *npufs_take_log(npufs_t *f);

#ifdef __cplusplus
}
#endif
#endif
