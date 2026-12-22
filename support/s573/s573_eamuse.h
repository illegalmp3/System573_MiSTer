/* s573_eamuse.h -- when is the e-Amusement network unit plugged in?
 *
 * GUITAR FREAKS 10th / 11th MIX and drummania 9th / 10thMIX keep part of their songs
 * on the hard drive of the unit in PCMCIA slot 2 (s573_npu.c, s573_npufs.c). Nobody has
 * to switch the unit on: it is there when a launch needs it --
 *   - the launcher loads the game's e-Amusement data disc: the game installs the songs;
 *   - the drive folder already holds songs: the game plays them.
 * In every other launch the slot is empty, as before these songs were supported.
 * s573mp3.debug overrides it: npu=1 always (for these four games), npu=0 never.
 * No Main dependencies: tests/test_s573_eamuse.c.  Released under the GNU GPL v2. */
#ifndef S573_EAMUSE_H
#define S573_EAMUSE_H
#ifdef __cplusplus
extern "C" {
#endif

/* The drive (its folder is <games>/<drive>.hdd) that goes with a file of one of the
 * four games -- a disc or a save, by the set's name or MAME's disc name, with or
 * without a folder and an extension. NULL: not one of them. The two versions of a game
 * share a drive; their data disc is the same. */
const char *s573_eamuse_drive(const char *file);

/* Is it an e-Amusement data disc: MAME's name (d40jca02.chd) or the launcher's
 * (drmn10m_eamuse.chd, which s573_resolve.c finds in the MAME files)? */
int s573_eamuse_is_data_disc(const char *file);

/* Does the drive folder hold at least one installed song? The installer writes a
 * song's stage/iNNNN/data_ver.bin last. */
int s573_eamuse_has_songs(const char *root);

#define S573_NPU_AUTO (-1)
int s573_eamuse_fit(int opt, int data_disc, int songs);

#ifdef __cplusplus
}
#endif
#endif
