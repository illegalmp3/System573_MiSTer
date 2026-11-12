/* Host test for s573ctl.cpp with Main stubbed: the order things happen in on the
 * console -- the poll runs before the launcher's files arrive, a device may have
 * read its map by then, the OSD option can change at any time. */
#include "host_ctl_stubs.h"
#include "../s573_ctl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>

void        s573ctl_poll(void);
void        s573_file_tx_note(const char *name, int index);
const char *s573_dir_name(int dir);
const char *s573_map_core_name(const char *core);

static unsigned osd = 0;
static char     ovr[1024] = "(never set)";
static int      reloads = 0, menu = 0, is573 = 1;
static char     dir[256];

uint32_t    user_io_status_get(const char *opt, int) { return strcmp(opt, "[113:111]") ? 0xdead : osd; }
void        set_ovr_buttons(char *s, int type) { if (type == 0) snprintf(ovr, sizeof ovr, "%s", s); }
/* Main's file calls: FileSeek returns 1 on success, FileReadAdv the bytes read */
static int opens = 0;
int FileOpen(fileTYPE *f, const char *name, char)
{
    char p[512]; snprintf(p, sizeof p, "%s/%s", dir, name);
    opens++;
    f->filp = fopen(p, "rb");
    if (!f->filp) return 0;
    fseek(f->filp, 0, SEEK_END); f->size = ftell(f->filp); fseek(f->filp, 0, SEEK_SET);
    return 1;
}
int FileSeek(fileTYPE *f, long long off, int origin) { return fseek(f->filp, (long)off, origin) == 0; }
int FileReadAdv(fileTYPE *f, void *buf, int len, int) { return (int)fread(buf, 1, (size_t)len, f->filp); }
int FileClose(fileTYPE *f) { if (f->filp) fclose(f->filp); f->filp = NULL; return 1; }
char        is_menu() { return (char)menu; }
void        s573_input_maps_reload(void) { reloads++; }
int         s573_core_is_573(void) { return is573; }
void        s573_logf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); if (getenv("V")) vprintf(fmt, ap); va_end(ap); }

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static void mk(const char *name, const char *hex, int pad)
{
    char p[512]; snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    for (int i = 0; i < pad; i++) fputc(0x5a, f);
    for (; hex[0] && hex[1]; hex += 2) { unsigned v; sscanf(hex, "%2x", &v); fputc((int)v, f); }
    fclose(f);
}
static void settle(void) { usleep(120000); s573ctl_poll(); }

int main(void)
{
    snprintf(dir, sizeof dir, "/tmp/s573ctl_test_XXXXXX");
    if (!mkdtemp(dir)) return 2;
    mk("drmn2m.cas", "5335373343020023", 600);     /* a pack + the DrumMania trailer */
    mk("gtrfrk5m.u6", "5335373343030220", 8);
    mk("ddrextrm.u6", "53353733430081a0", 8);
    mk("old.u6", "0112345678abcdef", 0);           /* staged before trailers existed */

    /* before the poll has ever run (any other core): nothing is changed */
    CHECK(s573_dir_name(0) == NULL, "direction names before the poll");
    CHECK(!strcmp(s573_map_core_name("System573"), "System573"), "map name before the poll");

    /* the core starts; nothing loaded yet -> DDR, the core's own names, no reload */
    s573ctl_poll();
    CHECK(!strcmp(ovr, ""), "DDR must leave the core's list (got \"%s\")", ovr);
    CHECK(reloads == 0, "no reload for DDR at start");
    CHECK(s573_dir_name(3) == NULL, "DDR directions are Main's");
    CHECK(!strcmp(s573_map_core_name("System573"), "System573"), "DDR map name");

    /* a file at another index is not looked at */
    s573_file_tx_note("drmn2m.cas", 4); settle();
    CHECK(!strcmp(ovr, ""), "index 4 is not the trailer file");

    /* the launcher's index-5 file arrives (.cas is the second extension: index 0x45) */
    s573_file_tx_note("drmn2m.cas", 0x45); s573ctl_poll();
    CHECK(strstr(ovr, "Cymbal") == ovr, "DrumMania names after the launcher's file (got \"%s\")", ovr);
    CHECK(reloads == 1, "maps read again under the DrumMania name (%d)", reloads);
    CHECK(s573_dir_name(3) && !strcmp(s573_dir_name(3), "HI-HAT"), "UP is the hi-hat");
    CHECK(!strcmp(s573_map_core_name("System573"), "System573_DrumMania"), "DrumMania map name");
    menu = 1; CHECK(s573_dir_name(3) == NULL, "the menu core's own mapping is untouched"); menu = 0;

    /* OSD forces DDR: back to the core's list and the DDR maps */
    osd = 1; settle();
    CHECK(!strcmp(ovr, ""), "OSD DDR gives the list back");
    CHECK(reloads == 2, "maps read again under the DDR name (%d)", reloads);
    CHECK(!strcmp(s573_map_core_name("System573"), "System573"), "DDR map name again");
    /* DDR <-> DDR Solo share names and maps: no reload */
    osd = 2; settle();
    CHECK(reloads == 2 && !strcmp(ovr, ""), "Solo shares the DDR maps");
    /* OSD Guitar Freaks */
    osd = 4; settle();
    CHECK(strstr(ovr, "Button R") == ovr && reloads == 3, "OSD Guitar Freaks");
    CHECK(!strcmp(s573_map_core_name("System573"), "System573_GuitarFreaks"), "guitar map name");
    CHECK(!strcmp(s573_dir_name(0), "KNOB RIGHT"), "RIGHT is the knob");
    /* back to Auto: the launcher's layout again */
    osd = 0; settle();
    CHECK(strstr(ovr, "Cymbal") == ovr && reloads == 4, "Auto returns to the launcher's layout");

    /* another index-5 load replaces the trailer, as in the fabric */
    s573_file_tx_note("old.u6", 5); s573ctl_poll();
    CHECK(!strcmp(ovr, "") && reloads == 5, "a file without a trailer is DDR");
    s573_file_tx_note("gtrfrk5m.u6", 5); s573ctl_poll();
    CHECK(strstr(ovr, "Button R") == ovr, "guitar trailer");
    s573_file_tx_note("ddrextrm.u6", 5); s573ctl_poll();
    CHECK(!strcmp(ovr, ""), "DDR trailer");
    s573_file_tx_note("missing.u6", 5); s573ctl_poll();
    CHECK(!strcmp(ovr, ""), "a missing file is DDR");

    /* not this core: the file is not opened at all */
    { int o = opens; is573 = 0; s573_file_tx_note("drmn2m.cas", 5); settle(); is573 = 1;
      CHECK(!strcmp(ovr, "") && opens == o, "another core's index-5 file is not opened"); }
    /* a file shorter than a trailer */
    mk("tiny.u6", "0102", 0);
    s573_file_tx_note("drmn2m.cas", 5); s573ctl_poll();
    s573_file_tx_note("tiny.u6", 5); s573ctl_poll();
    CHECK(!strcmp(ovr, ""), "a 2-byte file is DDR");

    if (fails) { printf("test_s573ctl: %d FAILED\n", fails); return 1; }
    printf("test_s573ctl: all passed\n");
    return 0;
}
