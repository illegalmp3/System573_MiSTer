# System 573 core -- status

The one live status page. Last updated 2026-12-28 (v0.6.0). The page this replaced (the
2026-09-09 evidence ledger and dump hashes) is `docs/archive/STATUS-2026-09-09.md`.
Dated notes in `docs/` are the record of how each thing was found; `docs/README.md`
says which ones still describe the current tree.

## What runs

Reported from the test machine, a SuperStation One (DE10-Nano, 128 MB SDRAM, a CRT over
composite/S-Video and a TV over HDMI, games on a USB SSD). "Credit" = a full credit of songs played with music.

| title | set | state | notes |
|---|---|---|---|
| Hyper Bishi Bashi Champ | hyperbbc | boots, flash-only | first flash title |
| Hyper Bishi Bashi Champ 2P | hypbbc2p | CD install works | |
| DDR Solo Bass Mix | ddrsbm | credit | first title with MP3 audio |
| DDR Solo 2000 | ddrs2k | credit | attract gameplay demo cuts off after ~2 s (open); Start works with the card reader on Auto since 2026-11-06 |
| Dancing Stage Euro Mix | dsem | credit | X76F041 cassette, stage PCB handshake |
| DDR USA | ddrusa | credit | ZS01 cassette |
| Dancing Stage feat. Disney's Rave | dsfdr | credit | two cassettes; credit played again December 2026: three songs in a row to their end, no underrun (session 89) |
| DDR 4th Mix | ddr4m | credit | first 32 MB PCMCIA title |
| DDR 4th Mix (J) | ddr4mj | installs, attract | from its MAME files (session 42); songs not reported |
| DDR 4th Mix Plus | ddr4mp | credit | sessions 60-65, December 2026 |
| DDR 4th Mix Plus Solo | ddr4mps | credit | sessions 74-110, December 2026 (the MP3 Board comparison title) |
| DDR 3rd Mix (A) | ddr3ma | installs and boots | songs not reported |
| DDR 3rd Mix (J) | ddr3mj | credit | streams songs from CD during play |
| DDR 3rd Mix Ver.Korea2 | ddr3mk | credit | installed from its MAME files, December 2026 (session 69) |
| DDR MAX | ddrmax | credit | |
| DDR MAX2 | ddrmax2 | credit | |
| DDR 5th Mix | ddr5m | runs | 60 fps confirmed |
| DDR Extreme | ddrextrm | credit | 60 fps arrows, full-speed background video, memory cards |
| Dancing Stage feat. Dreams Come True | dsfdct | credit | install converts a 3rd Mix cassette (README, Installing); fresh launch OK |
| DrumMania 5th Mix | drmn5m | credit | Multisession Unit emulated (firmware); test-mode unit check all OK (2026-12-05) |
| DrumMania 2nd, 3rd Mix | drmn2m, drmn3m | credit | 2026-10-20 |
| Guitar Freaks 10th, 11th Mix; DrumMania 9th Mix (JAA) | gtfrk10m, gtfrk11m, drmn9ma | play, with their e-Amusement songs | 2026-12-21, sessions 99-108, below |
| DrumMania 10th Mix | drmn10m | credit | installed from its MAME files (zip + disc in pcnfrk10m/) and played a credit, 2026-12-11 (session 71); needs the unit's session-play answers and its 47 "done" (2026-12-06); boot check "DEVICE 7 NOT FOUND" = no e-AMUSEMENT card reader, a warning |
| Guitar Freaks 3rd-11th Mix (digital) | gtrfrk3m-gtfrk11m | attract | all boot to attract (2026-12-06); no unit (MAME fits it to DrumMania only). 5th Mix (gtrfrk5m): credit (session 67); 7th, 10th, 11th: their own rows |
| Guitar Freaks 7th Mix, 8th Mix power-up | gtrfrk7m, gtrfrk8m | install, attract; 7th credit | upgrade kits: ERROR 194 on a blank save; the save starts from MAME's flash (GF 6th / GF 8th installed), then the disc installs G*B17 / G*C08 JBA (2026-12-06). GF 7th installed from its MAME files, the new save preloaded that way, and played a credit, 2026-12-11 (session 70) |
| Percussion Freaks 4th (KAA), 7th, 8th Mix | pcnfrk4mk, pcnfrk7m, pcnfrk8m | credit | November 2026, sessions 1-4: three to four songs each to their end; no unit needed |
| DrumMania 4th, 6th, 7th (the power-up), 8th Mix | drmn4m, drmn6m, drmn7m, drmn8m | attract | with the unit emulated (2026-12-06) |
| DrumMania 7th Mix (Ver. JAA), 9th Mix Ver. JAB | drmn7ma, drmn9m | launcher only | launchers added 2026-12-12 (drag and drop from their MAME files, held byte-equal to the stager); not yet run on hardware |
| Percussion Freaks 3rd (KAA), 5th, 9th, 10th (AAA); Guitar Freaks 5th (AAA) | pcnfrk3mk, 5m, 9m, 10m; gtrfrk5ma | install, attract | 2026-12-28, sessions 117-121: installed from their MAME files, booted from flash to attract with music; no credit in the logs. 5m and 10m passed their Multisession Unit check with the unit emulated; 9m has no check and gets no unit |
| Percussion Freaks 2nd (AAA, KAA), 3rd, 4th, 6th (AAA), 5th (KAA) | pcnfrk2m/2mk, 3m, 4m, 6m, 5mk | launcher only | added 2026-12-22 on a user's request: every Asian and Korean GF/DM/DDR set MAME has on the Digital I/O board now has a launcher (the others -- ddra, pcnfrka/pcnfrkk, gtrfrksa/ac/aa, gtrfrk2maa/mka -- are analog-board games). 4m and 6m get the Multisession Unit; 5mk has no check for it and gets none (docs/2026-12-03-multisession-unit.md). The e-Amusement songs of Percussion Freaks 9th/10th are not supported (own programs, not in s573_flashpatch.c). Not yet run on hardware |

Launchers in, not yet reported: ddr3mka, ddr3mp, ddr4ms, ddr4msj, dsem2. dsfdct:
installed and a credit played (2026-11-10), and it boots to gameplay on a fresh launch
with Cassette = Auto
(docs/2026-11-06-solo-reader-dsfdct-savestates.md).

Opening the MiSTer OSD pauses the game AND its MP3 music, and play resumes in
sync (confirmed on the SuperStation One 2026-10-17, and in the 2026-10-18 log: two mid-song
pauses, the MP3 read pointer frozen for exactly the paused seconds, no underrun;
docs/2026-10-02-osd-pause-music.md).

HDMI is back (2026-10-18): one bitstream drives an HDMI TV and the S-Video/composite
CRT at the same time, confirmed on the SuperStation One (docs/2026-10-18-hdmi-output.md).

Out of scope for this core as it stands:
the analog-board titles (2nd Mix family, dsfdcta, dsftkd) -- they play songs as
CD-DA tracks, which the core does not have (PCMCIA slot 1, the other thing they
need, is in since 2026-10-20: OSD "573 PCMCIA Card").

## e-Amusement songs (2026-12-21)

Guitar Freaks 10th/11th Mix and DrumMania 9th/10th Mix: the network unit in PCMCIA slot 2
and its hard drive (`rtl/s573_npu.v`, `support/s573/s573_npu.c`, `s573_npufs.c`; a folder,
`games/System573/<set>.hdd/`). The games install their e-Amusement songs from the data
disc and play them: all four on the console, sessions 96-105. The service itself is not
there; the games list the songs off line through changes to the program made as the flash
is served (`s573_flashpatch.c`; the .sav is untouched). The unit is plugged in only when a
launch needs it (`s573_eamuse.c`): an `[e-Amusement data]` launcher, or songs installed.
docs/2026-12-14-e-amusement-network-unit-research.md.

## Memory cards (2026-10-26)

DDR's memory card reader (the White I/O board on the JVS port) is in, for card files
and for real cards on SNAC: the board's CPU runs its own boot ROM and the program the
game uploads, emulated on the HPS; the 573's JVS MCU and the SNAC byte exchange are in
the fabric. OSD "573 Card Reader" (Auto = the titles whose MAME machine has the reader, from the
per-title trailer; it was all DDR profiles until 2026-11-06, which stopped DDR Solo 2000's
Start button), "573 P1/P2 Card" (File /
SNAC), "573 P1/P2 Card File" (S2/S3). Needs `885a01.bin` (MAME ddr3m*/ddr4m* zips)
in `games/System573`, or in the title's MAME zip (the launch-time resolver takes it from there). SuperStation One 2026-10-28: SNAC cards and a home-version .sav both
read and save in ddrextrm. Each player's "Card In/Out" button (map it in Define
System573 buttons) pulls the card file out when the game asks and pushes it back in.
docs/2026-10-26-white-io-reader.md.

## PS1 controllers on SNAC (2026-11-27)

OSD "573 SNAC Pads" (Off by default). The core polls a PS1 pad on each SNAC port
(`rtl/s573_snac_pad.v`, about 1 kHz) and maps it onto the same buttons as a USB pad
(`rtl/s573_snac_map.v`; DDR, DDR Solo, Guitar Freaks and DrumMania profiles); keyboard and USB pads keep
working beside it. A pad and a real memory card share a port's cable, as on a PS1.
Hardware: a user's PS1 DDR mat read correctly through a full session (every square,
Left+Right / Up+Down together); on the SuperStation One a PS1 pad and a real card on
port 1 together, 245 card reads + 14 writes with 0 errors (session 12, after two
cable-sharing fixes). The pad no longer drops out while the reader reads 16-20 card
frames at a credit's start (d14b978, d20886f; sessions 17 and 18: no drop-out, 0 card
errors). docs/2026-11-27-snac-pads.md.

## How the hardware is emulated

X76F100 (2026-12-08, v0.5.0): checked against the Xicor data sheet and changed where
MAME's model differs -- illegal commands get no ACK, a write needs exactly 8 bytes and
the STOP, reads wrap, and the 5 ms write cycle NAKs polling
(docs/2026-12-08-x76f100-datasheet.md). Hyper Bishi Bashi Champ (Euro, Japan) boots to
attract with it.

`docs/EMULATION.md`: part by part, whether the core models the real chip, re-creates
its firmware's behaviour, does it on the HPS, or leaves it out -- with the sources and
the plan for replacing the behavioural parts. The latest check of the whole core
against the sources is `docs/2026-11-02-source-review.md` (M48T58 month lengths,
Digital I/O readback values, comment and page corrections); it is in the current build.

## Open

* Intro / attract videos run slow on the Tier 1-2 titles (music ends ~5 s before
  the picture on ddr4m's intro). Not re-measured since the i-cache patch 0004 was
  retired (which fixed the same symptom in ddrextrm gameplay).
* ddrs2k attract demo cut-off (above). Same CD path as the ddr3mj wedge fixed
  2026-10-02; not re-tested on that build.
* The game-visible music position starts when the first MP3 frame has finished
  PLAYING; MAME's model starts it when the frame is DECODED
  (docs/2026-10-02-project-review.md, finding A). The player reports sync as
  spot-on, so nothing is planned unless real-hardware evidence says otherwise.
  Measured 2026-12-10 (DIO trace, branch `mp3-board`): the 0xcc counter starts
  39.3 ms (39.1-40.0 over 12 ddr4mp songs) after frame 1's first sample reaches the
  DAC; that timing plays ddr4mp PERFECT on a CRT with headphones on the console.
* DIO RAM test 22G/22H/22J BAD after an OSD Reset taken while a song streams
  (ddrsbm, 2026-12-07): s573_ddram_arb cleared its bus bookkeeping on the core reset
  while the DDR3 port and the PSX master (neither is ever reset) had traffic in
  flight. Fixed in RTL and simulated (docs/2026-12-07-dio-ram-reset.md); waiting
  for a hardware check.
* By inspection only, never observed: s573_cdimg S_STREAM on a short transfer, an
  auto-save armed by a cassette write during play (same review, finding F).
* Digital I/O MP3 registers follow MAME, not psx-spx's board measurements (feeder
  start/end word, 0xa0-0xa6 readback, key reload rules, 0xaa bit meanings, the LRCK
  sample counter): docs/2026-11-02-source-review.md D1, plan in EMULATION.md.
  A board model built from psx-spx (2026-12-08..10) is on branch `mp3-board`,
  SHELVED by illegalmp3's choice: in ddr4mp it came close to, not past, the MAME
  model's sync, its last step is calibrated against the MAME model rather than taken
  from hardware, and making it the default would mean re-testing every MP3 title
  (DDR, Guitar Freaks, DrumMania). Its status, numbers and what is left are in
  `docs/2026-12-08-mp3-board-model.md` on that branch.
* DrumMania / Guitar Freaks e-AMUSEMENT card reader (EXTIO, "DEVICE 7 NOT FOUND" at
  boot) is not emulated: DM10 shows DEVICE 7 NOT FOUND at boot and carries on loading;
  PLEASE WAIT A MOMENT then lasts about 5 s (illegalmp3, 2026-12-11). It shares
  SIO1 with the Multisession Unit (38400 Bd with cassette D7 = 1 vs 115200 Bd with
  D7 = 0, DM10 swuart 0x80072c44); the link does not gate on D7 yet, so its probes
  reach the unit and are dropped (docs/2026-12-03-multisession-unit.md). Parked
  2026-12-06 by illegalmp3's choice; to be picked up later.
* `sim`: s573_flash_erase aborts inside vvp in some runs and passes in others.
* The build PC has killed Quartus with access violations in quartus_fit and
  quartus_sta (docs/2026-10-02-review-steps-2-3.md). Re-run a dead build before
  diagnosing it.

## Current build

| | |
|---|---|
| bitstream | job 763 (`ca54cf7`, placement seed 11), HDMI + analog: 36,165 ALM (86 %), worst setup +0.048 ns (pll_hdmi) / hold +0.068 ns, all corners. Deployed 2026-11-29; the v0.4.0 release build (docs/2026-11-27-snac-pads.md). The pll_hdmi setup path is marginal: 6 of the 10 seeds tried for the SNAC builds missed it by 0.02-0.33 ns. Previous: job 752 (`57cc37f`), job 657 (`db97ddd`) |
| firmware | Main_MiSTer release 2026-10-10 + `support/s573` (MP3 service, card reader service, SNAC pad log, CD trace hook, .sav grow hook, card slot guard); job 761 build |
| PSX core | `psx/` submodule + `psx_patches/` (list and order: `tools/apply_psx_patches.sh`) |
| tests | `sim/`: 84 Icarus benches; `support/s573/tests`: `make test mutate`, `make wio wio-red` (needs 885a01.bin + a DDR GAME.DAT) |

## How things are done here

* **Build**: `tools/build-573.ps1` (Quartus 17.0, Windows; `-Crt` = the old analog-only variant), run as a job file
  through `tools/win/jobrunner.ps1`. It fails on negative slack and on undriven nets.
* **Sims and firmware**: WSL Ubuntu (`tools/wsl/`): `make -C sim`,
  `make -C support/s573/tests test mutate`, `tools/build-hps-mp3.sh all`.
* **Test**: SD card and USB drive moved by hand; the MiSTer is not on a network.
  The service's logs (`logs/System573/session-NNNNN.log`, one per session, listed in
  `sessions.txt`; switched on by `s573mp3.debug`) are the instrument. After copying a `.rbf`, read it back and compare.
* **Game files (users)**: MAME `<set>.zip` + CHD folder dropped into `games/System573`;
  MiSTer_System573 makes what each launcher names at launch, and files already there are
  used as they are (docs/2026-12-06-mame-staging.md). This replaced the Python stager for
  users (2026-12-07); it is no longer released or documented for them.
  **Every supported title has drag and drop** (illegalmp3, 2026-12-11): its launcher is in
  `mgl/`, the stager and resolver tables are generated from the launchers, and
  `support/s573/tests/test_s573_resolve.py` holds it byte-equal to the stager on
  illegalmp3's MAME collection (43/43 titles, job 957). Guitar Freaks 3rd/4th/6th-11th
  and DrumMania 10th had played from files staged by hand, with no launcher, until then.
* **Developer tools**: `tools/stage_573.py` (reads `ksys573.cpp`) writes the launchers in
  `mgl/`; `tools/s573_stage.py` stays in the repo only as the resolver's test reference
  (its generated title table, by `tools/gen_s573_titles.py`, is what
  `tools/gen_s573_resolve.py` builds the firmware's table from, and the host tests hold the
  resolver byte-equal to it).
