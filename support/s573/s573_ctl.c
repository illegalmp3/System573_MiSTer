/* s573_ctl.c - see s573_ctl.h */
#include "s573_ctl.h"
#include <string.h>

int s573_ctl_trailer_profile(const uint8_t *tail, size_t n)
{
    const uint8_t *t;
    uint8_t x = 0;
    int i;
    if (!tail || n < 8) return -1;
    t = tail + n - 8;
    if (memcmp(t, "S573C", 5)) return -1;
    for (i = 0; i < 7; i++) x ^= t[i];
#ifndef S573_CTL_MUT_NO_XOR
    if (x != t[7]) return -1;
#endif
    return t[5];
}

int s573_ctl_resolve(unsigned osd, int trailer)
{
    osd &= 7;
#ifdef S573_CTL_MUT_OSD_RAW
    if (osd) return (int)(osd & 3);
#else
    if (osd) return (int)((osd - 1) & 3);          /* menu 1..4 -> profile 0..3 */
#endif
#ifdef S573_CTL_MUT_TRAILER_ANY
    if (trailer >= 0) return trailer & 3;
#else
    if (trailer >= 0 && trailer < 4) return trailer;
#endif
    return S573_CTL_DDR;
}

/* The core's list (rtl/emu.sv "J1,"), for reference -- position n is joystick bit 4+n:
 *   Button 1/Pad UpLeft, Button 2/Select L, Button 3/Select R, Button 4/Pad UpRight,
 *   Coin, Start, Service, Test, L2, R2, L3, R3, Pause(Core), Card In/Out
 * L2..R3 reach nothing on this core (their sink was the PSX pad, psx_patches/0026),
 * and the card reader is a DDR cabinet's, so those are not asked for here.
 *
 * DrumMania (rtl/emu.sv p2_dm comment; MAME INPUT_PORTS_START(drmn)):
 *   P1 LEFT High Tom, RIGHT Low Tom, UP Hi-Hat, DOWN Snare, BUTTON 1 Cymbal,
 *   BUTTON 3 Bass Drum; Select L / Select R are the P2 LEFT / RIGHT lines, which
 *   the fabric also drives from player 1's Button 2 / Button 4.
 * Guitar Freaks (rtl/emu.sv p1_gf; MAME INPUT_PORTS_START(gtrfrks)):
 *   BUTTON 1/2/3 = R/G/B, the UP line = Pick (the fabric takes D-pad up or down),
 *   the DOWN line = Wailing (from Button 4), the LEFT/RIGHT lines = the effect
 *   knob's 2-bit position, stepped by D-pad left / right. */
static const char dm_buttons[] =
    "Cymbal,Select L,Bass Drum,Select R,Coin,Start,Service,Test,-,-,-,-,Pause(Core)";
static const char gf_buttons[] =
    "Button R (Red),Button G (Green),Button B (Blue),Wailing,Coin,Start,Service,Test,-,-,-,-,Pause(Core)";

const char *s573_ctl_buttons(int profile)
{
    switch (profile) {
    case S573_CTL_DM: return dm_buttons;
    case S573_CTL_GF: return gf_buttons;
    default:          return NULL;
    }
}

const char *s573_ctl_dir_name(int profile, int dir)
{
    /*                               RIGHT          LEFT           DOWN           UP */
    static const char *dm[4] = { "LOW TOM",    "HIGH TOM",   "SNARE",       "HI-HAT"    };
    static const char *gf[4] = { "KNOB RIGHT", "KNOB LEFT",  "PICK (DOWN)", "PICK (UP)" };
    if (dir < 0 || dir > 3) return NULL;
    switch (profile) {
    case S573_CTL_DM: return dm[dir];
    case S573_CTL_GF: return gf[dir];
    default:          return NULL;
    }
}

const char *s573_ctl_map_suffix(int profile)
{
    switch (profile) {
    case S573_CTL_DM: return "DrumMania";
    case S573_CTL_GF: return "GuitarFreaks";
    default:          return "";
    }
}

const char *s573_ctl_name(int profile)
{
    switch (profile) {
    case S573_CTL_DDR:  return "DDR";
    case S573_CTL_SOLO: return "DDR Solo";
    case S573_CTL_DM:   return "DrumMania";
    case S573_CTL_GF:   return "Guitar Freaks";
    default:            return "?";
    }
}
