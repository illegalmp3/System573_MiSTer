/* s573_flashpatch.h -- small changes to a game's program, made while its flash
 * image (.sav) is on its way to the core. The file on disk is never changed: a
 * block read gets the changed bytes, a block written back gets the original ones.
 *
 * One use so far: the 78 hard-drive songs of drummania 10thMIX. The game lists
 * them only while it is on line with the e-Amusement service, which closed; see
 * docs/2026-12-14-e-amusement-network-unit-research.md section 10. This is a game
 * patch, not hardware behaviour, and says so in the log.
 *
 * Released under the GNU GPL v2. */
#ifndef S573_FLASHPATCH_H
#define S573_FLASHPATCH_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* `sav`: the image's file name, "drmn10m.sav". `ofs`: where in the image buf[0]
 * is. Returns how many places were changed in this piece (0 = nothing to do). A
 * place is changed only if it holds exactly the expected bytes. */
int s573_flashpatch_read(const char *sav, uint64_t ofs, uint8_t *buf, int len);
int s573_flashpatch_write(const char *sav, uint64_t ofs, uint8_t *buf, int len);
/* places the table has for this image (0: none) */
int s573_flashpatch_count(const char *sav);

#ifdef __cplusplus
}
#endif
#endif
