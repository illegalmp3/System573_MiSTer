/*
 * s573cdread.cpp - MODE1/2048 discs straight from the CHD.
 *
 * Main's CD read for a CHD (support/psx/psx.cpp psx_read_cd; graft step 11 in
 * tools/build-hps-mp3.sh replaces its one mister_chd_read_sector() call with this)
 * always takes 2352 bytes from the start of the CHD frame. A MODE1/2048 track --
 * MAME's discs for Dancing Stage Euro Mix (936eaa), Dreams Come True (910jca02)
 * and DDR Solo 2000 (905aaa02) -- stores only the 2048 user bytes there, so that
 * read hands the core user data where the sync and header belong. Until now the
 * stager rebuilt such a disc as a raw cue/bin (make_mode1), and the launch-time
 * resolver did the same at first launch (41 s of black screen on the console).
 *
 * For this core, a sector of a 2048-byte track is now read as its 2048 bytes
 * and wrapped into the raw sector the stager's bin holds (s573_mode1_head, the
 * same recipe). `addr` is the sector number the core asked for: psx.cpp starts
 * the first track at 150 for a CHD and for a cue alike, so image sector n is
 * asked for as n + 150, the number its header carries in the stager's bin.
 * Any other track, and any other core, reads exactly as before.
 *
 * Held by support/s573/tests/test_s573_cdread.py, which runs psx.cpp's own
 * load_cue / load_chd / psx_read_cd (cut from the grafted source): the core must
 * get the same disc TOC and the same bytes for every sector from the CHD as from
 * the stager's cue/bin, and with this turned off (= stock Main) it must not.
 */
#include <stdint.h>
#include <libchdr/chd.h>
#include "../chd/mister_chd.h"
#include "s573_resolve.h"

extern int s573_core_is_573(void);                  /* s573mp3.cpp */

chd_error s573_chd_read_sector(chd_file *chd, int frame, int addr, int sector_size,
                               uint8_t *dst, uint8_t *hunkbuf, int *hunknum)
{
    chd_error err;
    if (sector_size != 2048 || !s573_core_is_573())
        return mister_chd_read_sector(chd, frame, 0, 0, 2352, dst, hunkbuf, hunknum);
    err = mister_chd_read_sector(chd, frame, 16, 0, 2048, dst, hunkbuf, hunknum);
    if (err == CHDERR_NONE) s573_mode1_head(dst, addr);
    return err;
}
