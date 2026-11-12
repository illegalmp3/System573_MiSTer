# "Define System573 buttons" follows the game's control layout (2026-11-11)

**Symptom (reported 2026-11-11).** With a DrumMania or Guitar Freaks title running,
*Define System573 buttons* still asked for the DDR controls -- RIGHT, LEFT, DOWN, UP,
"Button 1/Pad UpLeft", ... -- so the drum pads could not be told apart while mapping.

**Cause.** The names come from two fixed places, neither of which knows the title:
the bitstream's CONF_STR `"J1,..."` line (rtl/emu.sv), and Main's own four direction
names (menu.cpp `joy_button_map`). The control layout itself has been per title since
2026-10-20 (`ctl_profile`: OSD *573 Controls*, or the launcher's trailer on Auto), but
only inside the fabric.

**Fix: firmware only (`MiSTer_System573`), no bitstream.** Main already lets a core's
name list be replaced at run time (`input.cpp set_ovr_buttons`, what an `.mra`'s
`<buttons names=...>` uses). `support/s573/s573ctl.cpp` works out the layout the way
the fabric does and:

* replaces the button name list for the DrumMania and Guitar Freaks layouts;
* names the four directions for those layouts;
* keeps **one input map file per layout** (`System573_DrumMania_input_*_v3.map`,
  `System573_GuitarFreaks_input_*_v3.map`; DDR and DDR Solo keep
  `System573_input_*_v3.map`), so a pad or keyboard mapped for DDR stays mapped for
  DDR. A change of layout (the launcher's file arriving, or the OSD option) makes
  every device read its map again.

The layout rule is rtl/emu.sv's, restated in `support/s573/s573_ctl.c`:
OSD `status[113:111]` if not Auto, else the trailer profile of the index-5 file
(last 8 bytes: `"S573" 'C' profile card xor`, rtl/s573_cfg_trailer.v), else DDR. The
trailer is read from the same file Main sends to the core (`user_io_file_tx`).

| asked for | DrumMania | Guitar Freaks | joystick bit |
|---|---|---|---|
| (RIGHT) | LOW TOM | KNOB RIGHT | 0 |
| (LEFT) | HIGH TOM | KNOB LEFT | 1 |
| (DOWN) | SNARE | PICK (DOWN) | 2 |
| (UP) | HI-HAT | PICK (UP) | 3 |
| Button 1 | Cymbal | Button R (Red) | 4 |
| Button 2 | Select L | Button G (Green) | 5 |
| Button 3 | Bass Drum | Button B (Blue) | 6 |
| Button 4 | Select R | Wailing | 7 |
| Coin, Start, Service, Test, Pause(Core) | same | same | as the core's list |

L2 / R2 / L3 / R3 and Card In/Out are not asked for in these two layouts: the first
four reach nothing on this core (their sink was the PSX pad, psx_patches/0026) and the
card reader is a DDR cabinet's.

**Sources, and what is still MAME-only.** The joystick bit each control drives is the
fabric's (`p1_ctrl`, `p2_dm`, `p1_gf` in rtl/emu.sv). Which drum or guitar control sits
on which JAMMA line is MAME's `INPUT_PORTS_START(drmn)` / `(gtrfrks)`; psx-spx
(games.md) documents the DrumMania *lamp* wiring but not the pad wiring, and the
Konami-System-573-Documentation schematics stop at the JAMMA connector. So the names
above are exactly as sourced as the 2026-10-20 input maps were, and the same test
settles both: the game's own I/O CHECK (below).

**Main call sites** (added by `tools/build-hps-mp3.sh`, graft steps 6-9; each one is
found by its exact text and the build stops if Main's source has moved):
`user_io.cpp user_io_file_tx()` (the trailer), `input.cpp get_map_name()` (the map
name) and a new `s573_input_maps_reload()` at its end, `menu.cpp` (the direction name
in the mapping dialog and in `menu_button_name()`). All four do nothing until
`s573ctl_poll()` has run, and that runs only for this core.

**Tests.** `make -C support/s573/tests ctl`: `test_ctl` (trailer check, the rule
against a second writing of the fabric's expression for every OSD value and trailer
byte, and the name lists against the core's own `"J1,"` line read from rtl/emu.sv --
the names are only right while the positions agree) and `test_ctlsvc` (s573ctl.cpp
with Main stubbed: poll before the launcher's file, a `.cas` at index 0x45, OSD
overrides, map reloads, another core). Five mutations, each RED. Firmware built
2026-11-11 (job 685): `MiSTer_System573` md5 `beee7a94e3067e6e43cc827be710acfa`, on
Main release 2026-10-10; on the card since job 687 (previous kept as
`MiSTer_System573.prev-20261111a`).

## Test on the SuperStation One

1. Launch *DrumMania 2nd Mix* (573 Controls = Auto). Open the OSD -> *Define System573
   buttons*. It should ask, in order: LOW TOM, HIGH TOM, SNARE, HI-HAT, Cymbal,
   Select L, Bass Drum, Select R, Coin, Start, Service, Test, Pause(Core). Map them.
2. Press Test (or keyboard T) -> TEST MODE -> the I/O / input check. Hit each mapped
   control alone: the name the **game** lights must be the name the dialog gave it.
   Any row that differs is a wrong line in the map (fix: rtl or the table above,
   whichever the screen contradicts).
3. Launch a DDR title: the dialog asks for the DDR names as before, and the DDR
   mapping made earlier still works (it was not overwritten by step 1).
4. Guitar Freaks 5th Mix, when it boots: same check; additionally tap KNOB RIGHT four
   times and KNOB LEFT four times on the I/O check and note the knob value after each
   tap (MAME: 0, 1, 2, 3, 0 going right).
5. The session log (`logs/System573/session-NNNNN.log`) has one `s573ctl: controls:`
   line per layout change and one `s573ctl: index-5 file` line per launcher.

A DrumMania or Guitar Freaks mapping made before this build was saved under the DDR
file name, so those two layouts need mapping once more.
