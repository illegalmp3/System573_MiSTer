/* s573_npufs.c -- the e-Amusement network unit's hard drive, kept in a folder.
 * See s573_npufs.h. Released under the GNU GPL v2. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "s573_npufs.h"

#define FORMAT_FILE ".npufs-format"    /* the format arguments; never listed to the game */

/* iomanX-style values the game uses (s573_npufs.h) */
#define IOX_O_RDONLY 0x0001
#define IOX_O_WRONLY 0x0002
#define IOX_O_RDWR   0x0003
#define IOX_O_APPEND 0x0100
#define IOX_O_CREAT  0x0200
#define IOX_O_TRUNC  0x0400
#define IOX_O_EXCL   0x0800
#define IOX_S_IFDIR  0x1000
#define IOX_S_IFREG  0x2000

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v)
{
#ifndef S573_NPUFS_MUT_BIG_ENDIAN
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
#else
    p[3] = (uint8_t)v; p[2] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v >> 16); p[0] = (uint8_t)(v >> 24);   /* RED: unswapped */
#endif
}

/* a name field of the request: at most n bytes, NUL-terminated here */
static void field(char *dst, size_t dn, const uint8_t *pl, int len, int off, int n)
{
    int i, k = 0;
    for (i = off; i < off + n && i < len && k < (int)dn - 1 && pl[i]; i++) dst[k++] = (char)pl[i];
    dst[k] = 0;
}

static int err(void)
{
    int e = errno ? errno : EIO;
    if (e == ENOTEMPTY) return -90;     /* newlib's ENOTEMPTY (the toolchain the game and the unit were built with) */
    return -e;
}

/* the device a name is on: before ':' less unit digits; "ram" or the drive */
static int dev_of(const char *name)
{
#ifdef S573_NPUFS_MUT_ONE_DEVICE
    (void)name; return NPUFS_DEV_DRIVE;              /* RED: one folder for both devices */
#else
    const char *c = strchr(name, ':');
    size_t n;
    if (!c) return NPUFS_DEV_DRIVE;
    n = (size_t)(c - name);
    while (n && name[n - 1] >= '0' && name[n - 1] <= '9') n--;
    return (n == 3 && !strncmp(name, "ram", 3)) ? NPUFS_DEV_RAM : NPUFS_DEV_DRIVE;
#endif
}

/* "atam:/stage/i0016/x", "atam0:/D40/net_id.bin", "atam:game_type.bin" (relative
 * to that device's chdir), "ram:/x" -> the device's folder + "/...".
 * The game's names never leave the folder: no "..", no absolute escape. */
static int host_path(npufs_t *f, const char *name, char *out, size_t on)
{
    const char *p = strchr(name, ':'), *s;
    npufs_dev_t *d = &f->dev[dev_of(name)];
    char rel[512];
    size_t n;
    p = p ? p + 1 : name;
    if (*p == '/') snprintf(rel, sizeof rel, "%s", p);
    else snprintf(rel, sizeof rel, "%s%s%s", d->cwd, (d->cwd[strlen(d->cwd) - 1] == '/') ? "" : "/", p);
    for (s = rel; (s = strstr(s, "..")) != 0; s += 2)
        if ((s == rel || s[-1] == '/') && (s[2] == 0 || s[2] == '/')) { errno = EACCES; return -1; }
    n = strlen(rel);
    while (n > 1 && rel[n - 1] == '/') rel[--n] = 0;          /* "atam:/" and "/x/" */
    if (strstr(rel, FORMAT_FILE)) { errno = ENOENT; return -1; }
    if (snprintf(out, on, "%s%s", d->root, strcmp(rel, "/") ? rel : "") >= (int)on) { errno = ENAMETOOLONG; return -1; }
    return 0;
}

void npufs_init(npufs_t *f, const char *root, const char *ram_root)
{
    int i;
    memset(f, 0, sizeof *f);
    snprintf(f->root, sizeof f->root, "%s", root);
    snprintf(f->dev[NPUFS_DEV_DRIVE].root, sizeof f->dev[0].root, "%s", root);
    snprintf(f->dev[NPUFS_DEV_RAM].root, sizeof f->dev[1].root, "%s", ram_root);
    for (i = 0; i < NPUFS_FDS; i++) f->fd[i] = -1;
    strcpy(f->dev[0].cwd, "/");
    strcpy(f->dev[1].cwd, "/");
}

void npufs_close_all(npufs_t *f)
{
    int i;
    for (i = 0; i < NPUFS_FDS; i++) {
        if (f->fd[i] >= 0) close(f->fd[i]);
        if (f->dir[i]) closedir((DIR *)f->dir[i]);
        f->fd[i] = -1; f->dir[i] = 0;
    }
    for (i = 0; i < 2; i++) { f->dev[i].mounted = 0; strcpy(f->dev[i].cwd, "/"); }
}

static int new_handle(npufs_t *f)
{
    int i;
    for (i = 0; i < NPUFS_FDS; i++) if (f->fd[i] < 0 && !f->dir[i]) return i;
    return -1;
}

/* iox_stat_t: mode, attr, size, ctime[8], atime[8], mtime[8], hisize, private[6] */
static void put_time(uint8_t *p, time_t t)
{
    struct tm tm;
    if (!gmtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
    p[0] = 0; p[1] = (uint8_t)tm.tm_sec; p[2] = (uint8_t)tm.tm_min; p[3] = (uint8_t)tm.tm_hour;
    p[4] = (uint8_t)tm.tm_mday; p[5] = (uint8_t)(tm.tm_mon + 1);
    p[6] = (uint8_t)(tm.tm_year + 1900); p[7] = (uint8_t)((tm.tm_year + 1900) >> 8);
}
static void put_stat(uint8_t *p, const struct stat *st)
{
    uint32_t mode = (S_ISDIR(st->st_mode) ? IOX_S_IFDIR : IOX_S_IFREG) | (st->st_mode & 0777);
    memset(p, 0, 0x40);
    put32(p + 0x00, mode);
    put32(p + 0x04, 0);
    put32(p + 0x08, (uint32_t)st->st_size);
    put_time(p + 0x0c, st->st_ctime);
    put_time(p + 0x14, st->st_atime);
    put_time(p + 0x1c, st->st_mtime);
    put32(p + 0x24, (uint32_t)((uint64_t)st->st_size >> 32));
}

/* the format arguments, kept beside the drive's files */
static int save_format(npufs_t *f, int dv, const char *dev, const uint8_t *args, int n)
{
    char p[512];
    FILE *o;
    snprintf(p, sizeof p, "%s/" FORMAT_FILE, f->dev[dv].root);
    if (!(o = fopen(p, "wb"))) return -1;
    fprintf(o, "%s\n", dev);
    fwrite(args, 1, (size_t)n, o);
    fclose(o);
    return 0;
}
static int load_format(npufs_t *f, int dv, char *dev, size_t dn, uint8_t *args, int max)
{
    char p[512];
    FILE *o;
    int n;
    snprintf(p, sizeof p, "%s/" FORMAT_FILE, f->dev[dv].root);
    if (!(o = fopen(p, "rb"))) return -1;
    if (!fgets(dev, (int)dn, o)) { fclose(o); return -1; }
    dev[strcspn(dev, "\n")] = 0;
    n = (int)fread(args, 1, (size_t)max, o);
    fclose(o);
    return n;
}

int npufs_format_args(npufs_t *f, uint32_t *w, int max_words)
{
    char dev[128];
    uint8_t a[NPUFS_FORMAT_MAX];
    int n = load_format(f, NPUFS_DEV_DRIVE, dev, sizeof dev, a, sizeof a), i;
    if (n <= 0) return 0;
    for (i = 0; i < n / 4 && i < max_words; i++) w[i] = le32(a + 4 * i);
    return i;
}

/* "atam:0,4G" -> sectors of 512 bytes, as the game reads its own string (DM10
 * 0x80055ee0: number after the comma; k << 1, M << 11, G << 21) */
static uint32_t dev_sectors(const char *dev)
{
    const char *c = strchr(dev, ',');
    uint32_t n = 0;
    if (!c) return 0;
    for (c++; *c >= '0' && *c <= '9'; c++) n = n * 10 + (uint32_t)(*c - '0');
    if (*c == 'k') n <<= 1; else if (*c == 'M') n <<= 11; else if (*c == 'G') n <<= 21;
    return n;
}

/* remove everything in the drive's folder (format) -- only inside the root */
static void wipe(const char *dir, int depth)
{
    DIR *d;
    struct dirent *e;
    char p[1024];
    struct stat st;
    if (depth > 16 || !(d = opendir(dir))) return;
    while ((e = readdir(d)) != 0) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) { wipe(p, depth + 1); rmdir(p); }
        else unlink(p);
    }
    closedir(d);
}

static void mkdirs(const char *path)
{
    char p[512];
    size_t i;
    snprintf(p, sizeof p, "%s", path);
    for (i = 1; p[i]; i++) if (p[i] == '/') { p[i] = 0; mkdir(p, 0777); p[i] = '/'; }
    mkdir(p, 0777);
}

#include <stdarg.h>
static void logline(npufs_t *f, const char *fmt, ...)
{
    char line[700];
    va_list ap;
    int n;
    if (!f->verbose) return;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n'; line[n] = 0;
    if (f->log_len + n >= (int)sizeof f->log) { f->log_lost++; return; }
    memcpy(f->log + f->log_len, line, (size_t)n + 1);
    f->log_len += n;
}
const char *npufs_take_log(npufs_t *f)
{
    static char out[sizeof f->log + 64];
    int n = f->log_len;
    if (!n && !f->log_lost) return "";
    memcpy(out, f->log, (size_t)n); out[n] = 0;
    if (f->log_lost) { snprintf(out + n, sizeof out - (size_t)n, "(%d lines not logged: too many at once)\n", f->log_lost); f->log_lost = 0; }
    f->log_len = 0; f->log[0] = 0;
    return out;
}
#define NOTE(...) logline(f, __VA_ARGS__)

int npufs_request(npufs_t *f, uint8_t type, const uint8_t *pl, int len, uint8_t *rep)
{
    char a[260], b[260], hp[512], hq[512];
    struct stat st;
    int32_t r = -1;
    int rlen = 4, h;
    uint32_t w0 = len >= 4 ? le32(pl) : 0, w1 = len >= 8 ? le32(pl + 4) : 0, w2 = len >= 12 ? le32(pl + 8) : 0;

    if (type != 0x37 && (type < 0x40 || type > 0x54)) return -1;
    f->ops++;
    errno = 0;
    switch (type) {
    case 0x37:          /* unit 0x8010ea98: takes a 16-bit size (at least 0x400), answers 0 */
        r = 0;
        NOTE("set size %u -> 0", (unsigned)(w0 & 0xffff));
        break;
    case 0x40:          /* FileSystem_Initialize(a, b) (0x8010f19c) */
        mkdirs(f->dev[NPUFS_DEV_DRIVE].root);
        mkdirs(f->dev[NPUFS_DEV_RAM].root);
        r = (stat(f->root, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : err();
        NOTE("initialize(%u, %u) -> %d", (unsigned)w0, (unsigned)w1, (int)r);
        break;
    case 0x41: {        /* open(name[0x100], flags @0x100, mode @0x104) (0x8010f25c) */
        uint32_t fl = len >= 0x108 ? le32(pl + 0x100) : 0, mode = len >= 0x108 ? le32(pl + 0x104) : 0;
        int o = 0, fd;
        field(a, sizeof a, pl, len, 0, 0x100);
        switch (fl & 3) { case IOX_O_WRONLY: o = O_WRONLY; break; case IOX_O_RDWR: o = O_RDWR; break; default: o = O_RDONLY; }
        if (fl & IOX_O_APPEND) o |= O_APPEND;
        if (fl & IOX_O_CREAT)  o |= O_CREAT;
        if (fl & IOX_O_TRUNC)  o |= O_TRUNC;
        if (fl & IOX_O_EXCL)   o |= O_EXCL;
#ifdef S573_NPUFS_MUT_POSIX_FLAGS
        o = (int)fl;                                   /* RED: the flags passed through as if POSIX */
#endif
        if ((h = new_handle(f)) < 0) { r = -24; }
        else if (host_path(f, a, hp, sizeof hp) < 0) r = err();
        else if ((fd = open(hp, o | O_CLOEXEC, (mode & 0777) ? (mode & 0777) : 0666)) < 0) r = err();
        else if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) { close(fd); r = -21; }
        else { f->fd[h] = fd; f->fdev[h] = dev_of(a); r = h; snprintf(f->name[h], sizeof f->name[h], "%.127s", a); f->rd[h] = f->wr[h] = 0; }
        NOTE("open(%s, %#x) -> %d", a, (unsigned)fl, (int)r);
        break;
    }
    case 0x42:          /* close(fd) (0x8010f320) */
        if (w0 < NPUFS_FDS && f->fd[w0] >= 0) {
            close(f->fd[w0]); f->fd[w0] = -1; r = 0;
            NOTE("close(%u) -> 0  [%s: read %u, wrote %u bytes]", (unsigned)w0, f->name[w0], (unsigned)f->rd[w0], (unsigned)f->wr[w0]);
        } else {
            r = -9;
            NOTE("close(%u) -> %d", (unsigned)w0, (int)r);
        }
        break;
    case 0x43: {        /* read(fd, n) -> result, data (0x8010f3b4; reply length 4 + result) */
        uint32_t n = w1 > NPUFS_REPLY_MAX - 4 ? NPUFS_REPLY_MAX - 4 : w1;
        ssize_t k;
        if (w0 >= NPUFS_FDS || f->fd[w0] < 0) r = -9;
        else if ((k = read(f->fd[w0], rep + 4, n)) < 0) r = err();
        else { r = (int32_t)k; f->bytes_out += (uint32_t)k; f->rd[w0] += (uint32_t)k;
#ifndef S573_NPUFS_MUT_READ_NO_DATA
            rlen = 4 + (int)k;
#endif
        }
        if (r < 0) NOTE("read(%u, %u) -> %d", (unsigned)w0, (unsigned)w1, (int)r);
        break;
    }
    case 0x44: {        /* write(fd, n, data @8) (0x8010f488) */
        uint32_t n = w1;
        ssize_t k;
        if (n > (uint32_t)(len > 8 ? len - 8 : 0)) n = (uint32_t)(len > 8 ? len - 8 : 0);
        if (w0 >= NPUFS_FDS || f->fd[w0] < 0) r = -9;
        else if ((k = write(f->fd[w0], pl + 8, n)) < 0) r = err();
        else { r = (int32_t)k; f->bytes_in += (uint32_t)k; f->wr[w0] += (uint32_t)k; if (f->fdev[w0] == NPUFS_DEV_DRIVE) f->unsaved += (uint32_t)k; }
        if (r != (int32_t)w1) NOTE("write(%u, %u) -> %d", (unsigned)w0, (unsigned)w1, (int)r);
        break;
    }
    case 0x45: {        /* lseek(fd, offset, whence) (0x8010f548) */
        off_t k;
        int wh = w2 == 1 ? SEEK_CUR : w2 == 2 ? SEEK_END : SEEK_SET;
        if (w0 >= NPUFS_FDS || f->fd[w0] < 0) r = -9;
        else if ((k = lseek(f->fd[w0], (off_t)(int32_t)w1, wh)) < 0) r = err();
        else r = (int32_t)k;
        if (r < 0) NOTE("lseek(%u, %d, %u) -> %d", (unsigned)w0, (int)w1, (unsigned)w2, (int)r);
        break;
    }
    case 0x47: {        /* dopen(name) (0x8010f820) */
        DIR *d;
        field(a, sizeof a, pl, len, 0, 0x100);
        if ((h = new_handle(f)) < 0) r = -24;
        else if (host_path(f, a, hp, sizeof hp) < 0) r = err();
        else if (!(d = opendir(hp))) r = err();
        else { f->dir[h] = d; f->fdev[h] = dev_of(a); r = h; }
        NOTE("dopen(%s) -> %d", a, (int)r);
        break;
    }
    case 0x48:          /* dclose(fd) (0x8010f890) */
        if (w0 < NPUFS_FDS && f->dir[w0]) { closedir((DIR *)f->dir[w0]); f->dir[w0] = 0; r = 0; } else r = -9;
        NOTE("dclose(%u) -> %d", (unsigned)w0, (int)r);
        break;
    case 0x49: {        /* dread(fd) -> result, iox_dirent_t (0x8010f924: reply 0x148) */
        struct dirent *e;
        memset(rep + 4, 0, 0x144);
        rlen = 0x148;
        if (w0 >= NPUFS_FDS || !f->dir[w0]) r = -9;
        else {
            r = 0;
            while ((e = readdir((DIR *)f->dir[w0])) != 0) {
                if (!strcmp(e->d_name, FORMAT_FILE) || strlen(e->d_name) > 255) continue;
                if (fstatat(dirfd((DIR *)f->dir[w0]), e->d_name, &st, 0) != 0) memset(&st, 0, sizeof st);
                put_stat(rep + 4, &st);
                memcpy(rep + 4 + 0x40, e->d_name, strlen(e->d_name));
                r = (int32_t)strlen(e->d_name);        /* > 0: an entry; 0: the end */
                break;
            }
        }
        NOTE("dread(%u) -> %d", (unsigned)w0, (int)r);
        break;
    }
    case 0x4a:          /* remove(name) (0x8010fac0) */
        field(a, sizeof a, pl, len, 0, 0x100);
        r = (host_path(f, a, hp, sizeof hp) < 0 || unlink(hp) < 0) ? err() : 0;
        NOTE("remove(%s) -> %d", a, (int)r);
        break;
    case 0x4b:          /* mkdir(name, mode @0x100) (0x8010fb30) */
        field(a, sizeof a, pl, len, 0, 0x100);
        r = (host_path(f, a, hp, sizeof hp) < 0 || mkdir(hp, 0777) < 0) ? err() : 0;
        NOTE("mkdir(%s) -> %d", a, (int)r);
        break;
    case 0x4c:          /* rmdir(name) (0x8010fbcc) */
        field(a, sizeof a, pl, len, 0, 0x100);
        r = (host_path(f, a, hp, sizeof hp) < 0 || rmdir(hp) < 0) ? err() : 0;
        NOTE("rmdir(%s) -> %d", a, (int)r);
        break;
    case 0x4d:          /* getstat(name) -> result, iox_stat_t (0x8010fc3c: reply 0x44) */
        field(a, sizeof a, pl, len, 0, 0x100);
        memset(rep + 4, 0, 0x40);
        rlen = 0x44;
        if (host_path(f, a, hp, sizeof hp) < 0 || stat(hp, &st) < 0) r = err();
        else { put_stat(rep + 4, &st); r = 0; }
        NOTE("getstat(%s) -> %d", a, (int)r);
        break;
    case 0x4e:          /* chstat(name, stat @0x100, mask @0x140) (0x8010fdb8): times only matter to nobody here */
        field(a, sizeof a, pl, len, 0, 0x100);
        r = (host_path(f, a, hp, sizeof hp) < 0 || stat(hp, &st) < 0) ? err() : 0;
        NOTE("chstat(%s, mask %#x) -> %d", a, len >= 0x144 ? (unsigned)le32(pl + 0x140) : 0u, (int)r);
        break;
    case 0x4f:          /* rename(old, new @0x100) (0x8010ff54) */
        field(a, sizeof a, pl, len, 0, 0x100);
        field(b, sizeof b, pl, len, 0x100, 0x100);
        r = (host_path(f, a, hp, sizeof hp) < 0 || host_path(f, b, hq, sizeof hq) < 0 || rename(hp, hq) < 0) ? err() : 0;
        NOTE("rename(%s, %s) -> %d", a, b, (int)r);
        break;
    case 0x50:          /* chdir(name) (0x8010ffcc) */
        field(a, sizeof a, pl, len, 0, 0x100);
        if (host_path(f, a, hp, sizeof hp) < 0 || stat(hp, &st) < 0) r = err();
        else if (!S_ISDIR(st.st_mode)) r = -20;
        else {
            npufs_dev_t *d = &f->dev[dev_of(a)];
            snprintf(d->cwd, sizeof d->cwd, "%s", hp + strlen(d->root));
            if (!d->cwd[0]) strcpy(d->cwd, "/");
            r = 0;
        }
        NOTE("chdir(%s) -> %d", a, (int)r);
        break;
    case 0x51: {        /* mount(fs[0x40], arglen @0x40, dev[0x40] @0x44, flag @0x84, args @0x88) (0x8011003c):
                         * session 94 "mount(pythonfs, atam:0,4G)" */
        char dev[128];
        uint8_t fa[NPUFS_FORMAT_MAX];
        int dv;
        field(a, sizeof a, pl, len, 0, 0x40);
        field(b, sizeof b, pl, len, 0x44, 0x40);
        dv = dev_of(strchr(b, ':') ? b : a);
        if (load_format(f, dv, dev, sizeof dev, fa, sizeof fa) < 0) { r = -19; }   /* ENODEV: never formatted */
        else { f->dev[dv].mounted = 1; r = 0; }
        NOTE("mount(%s, %s) -> %d", a, b, (int)r);
        break;
    }
    case 0x52:          /* umount(name) (0x80110160) */
        field(a, sizeof a, pl, len, 0, 0x40);
        f->dev[dev_of(a)].mounted = 0;
        r = 0;
        NOTE("umount(%s) -> 0", a);
        break;
    case 0x53: {        /* devctl(name[0x40], cmd @0x40, arglen @0x44, buflen @0x48, args @0x4c) (0x801101d0) */
        uint32_t cmd = len >= 0x44 ? le32(pl + 0x40) : 0, buflen = len >= 0x4c ? le32(pl + 0x48) : 0;
        uint32_t fw[NPUFS_FORMAT_MAX / 4];
        char dev[128];
        uint8_t fa[NPUFS_FORMAT_MAX];
        int nf;
        field(a, sizeof a, pl, len, 0, 0x40);
        if (buflen > NPUFS_REPLY_MAX - 4) buflen = NPUFS_REPLY_MAX - 4;
        memset(rep + 4, 0, buflen);
        rlen = 4 + (int)buflen;
        nf = load_format(f, dev_of(a), dev, sizeof dev, fa, sizeof fa);
        if (cmd == 2 && nf >= 20) {
            /* the file system's geometry, as DM10's mt_hd_init (0x80055ec8..0x80055fd4)
             * checks it against the arguments it formats with: {8, 1, 1, 2, 0x4000}
             * -> { (sectors - a0) / (a1 + a2), a1, a2, a4 >> 9 } */
            int i;
            uint32_t sec = dev_sectors(dev);
            for (i = 0; i < 5; i++) fw[i] = le32(fa + 4 * i);
            if (buflen >= 16 && fw[1] + fw[2]) {
                put32(rep + 4,  (sec - fw[0]) / (fw[1] + fw[2]));
                put32(rep + 8,  fw[1]);
                put32(rep + 12, fw[2]);
                put32(rep + 16, fw[4] >> 9);
            }
            r = 0;
        } else r = -22;
        NOTE("devctl(%s, %u, %u) -> %d", a, (unsigned)cmd, (unsigned)buflen, (int)r);
        break;
    }
    case 0x54: {        /* format(dev[0x40], fs[0x40] @0x40, arglen @0x80, args @0x84) (0x8011039c) */
        uint32_t n = len >= 0x84 ? le32(pl + 0x80) : 0;
        const char *dev;
        field(a, sizeof a, pl, len, 0, 0x40);
        field(b, sizeof b, pl, len, 0x40, 0x40);
        if (n > NPUFS_FORMAT_MAX) n = NPUFS_FORMAT_MAX;
        if (n > (uint32_t)(len > 0x84 ? len - 0x84 : 0)) n = (uint32_t)(len > 0x84 ? len - 0x84 : 0);
        dev = strchr(a, ':') ? a : b;
        {
            int dv = dev_of(dev), i;
            npufs_dev_t *d = &f->dev[dv];
            for (i = 0; i < NPUFS_FDS; i++) if (f->fdev[i] == dv) {      /* only this device's handles */
                if (f->fd[i] >= 0) close(f->fd[i]);
                if (f->dir[i]) closedir((DIR *)f->dir[i]);
                f->fd[i] = -1; f->dir[i] = 0; f->fdev[i] = 0;
            }
            d->mounted = 0; strcpy(d->cwd, "/");
            mkdirs(d->root);
            wipe(d->root, 0);
            r = save_format(f, dv, dev, pl + 0x84, (int)n) < 0 ? err() : 0;
        }
        NOTE("format(%s, %s, %u bytes) -> %d", a, b, (unsigned)n, (int)r);
        break;
    }
    default:            /* 0x46 ioctl: not met yet */
        r = -22;
        NOTE("type %02x not served -> -22", type);
        break;
    }
    if (r < 0) f->errors++;
    put32(rep, (uint32_t)r);
    return rlen;
}

uint32_t npufs_settled(npufs_t *f, uint64_t now_ms, uint32_t quiet_ms)
{
    uint32_t n = f->unsaved;
#ifdef S573_NPUFS_MUT_QUIET_SHORT
    quiet_ms = 2000;                                   /* RED: "saved" between two songs */
#endif
    if (f->ops != f->seen_ops) { f->seen_ops = f->ops; f->quiet_since = now_ms; return 0; }
    if (!n || now_ms - f->quiet_since < quiet_ms) return 0;
    f->unsaved = 0;
    return n;
}
