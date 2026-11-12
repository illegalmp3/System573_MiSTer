/*
 * s573_ctl.h - the control layout of the running title, as Main needs it
 *              (2026-11-11).
 *
 * WHY. The core's control layout is per title (rtl/emu.sv ctl_profile: DDR, DDR
 * Solo, DrumMania, Guitar Freaks), but the names Main shows in "Define System573
 * buttons" are one fixed list in the bitstream's CONF_STR (the "J1," line) plus
 * Main's own RIGHT / LEFT / DOWN / UP -- so a DrumMania player was asked for
 * arrows. Main lets the list be replaced at run time (input.cpp set_ovr_buttons,
 * what an .mra's <buttons names=...> uses), and this binary is ours, so the
 * names follow the layout, and each layout keeps its own input map file: a
 * keyboard or pad mapped for DDR stays mapped for DDR.
 *
 * The layout is resolved exactly as the fabric resolves it (rtl/emu.sv):
 *     OSD "573 Controls" (status[113:111]) != Auto  ->  that entry
 *     else the launcher's trailer profile, when the index-5 file has one
 *     else DDR
 * The trailer is the last 8 bytes of the index-5 file (rtl/s573_cfg_trailer.v):
 *     "S573" 'C' profile card xor(bytes 0..6)
 *
 * WHAT IS SOURCED. Which name goes on which control follows the lines the fabric
 * drives (rtl/emu.sv p1_ctrl / p2_dm / p1_gf) and MAME's INPUT_PORTS names for
 * those lines (ksys573.cpp drmn, gtrfrks). psx-spx documents the DrumMania lamp
 * wiring but not the pad wiring, so the drum and guitar names are MAME's until
 * the games' own I/O CHECK screens have been read on the console.
 *
 * Plain C, no Main headers: the host test (tests/test_s573_ctl.c) runs it.
 */
#ifndef S573_CTL_H
#define S573_CTL_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { S573_CTL_DDR = 0, S573_CTL_SOLO = 1, S573_CTL_DM = 2, S573_CTL_GF = 3 };

/* The profile byte of a trailer in the last 8 bytes of a file's tail (`n` bytes
 * ending at the end of the file), or -1 when there is no valid trailer. */
int s573_ctl_trailer_profile(const uint8_t *tail, size_t n);

/* rtl/emu.sv ctl_profile. `osd` = status[113:111]; `trailer` = the value above. */
int s573_ctl_resolve(unsigned osd, int trailer);

/* The replacement for the core's "J1," name list, or NULL: the core's own.
 * Positions are joystick bits 4.. exactly as in the core's list; "-" = not asked. */
const char *s573_ctl_buttons(int profile);

/* The name for Main's direction `dir` (0 RIGHT, 1 LEFT, 2 DOWN, 3 UP), or NULL:
 * Main's own. */
const char *s573_ctl_dir_name(int profile, int dir);

/* What is added to the core name in the input map file name ("" = nothing, so the
 * DDR layouts keep the files they have always had). */
const char *s573_ctl_map_suffix(int profile);

const char *s573_ctl_name(int profile);

#ifdef __cplusplus
}
#endif
#endif
