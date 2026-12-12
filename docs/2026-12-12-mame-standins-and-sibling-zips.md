# MAME's stand-in ROMs built from the table; other versions' zips searched (2026-12-12)

## The report

The tester whose DrumMania Cassette Errors led to `2026-12-12-cassette-serial-from-dump.md`
ran the test build (session logs 6-8):

* **DrumMania 2nd Mix: ERROR 147** ("checksum error", every onboard flash chip BAD).
  The game cassette now authenticates (ZS01: 12 packets, `crc_ok=1`), but
  `drmn2m.cas: NOT MADE -- ge912ja.u6 (CRC af09e43c) is not in drmn2m.zip, pcnfrk2m.zip,
  sys573.zip, k573mcr.zip` and `index-5 file drmn2m.cas: cannot open`: no install
  cassette, so nothing could be installed and the game found the flash empty.
* **DrumMania 4th Mix: ERROR 194** ("a different game is installed -- G*A23JA*
  drummania 3rdMIX must be installed first"). The cassette authenticates (16 packets,
  `crc_ok=1`), but `drmn4m.sav: NOT MADE -- gea25jaa.27m (CRC 118fa45a) is not in
  drmn4m.zip, ...`: no save preloaded with the previous game, as MAME preloads it.
* **DrumMania 9th Mix**, with the JAA launcher (`drmn9ma`): `drmn9ma.u1: NOT MADE --
  gcd09jaa.u1 (CRC f73f2f6b) is not in drmn9ma.zip, pcnfrk9m.zip, sys573.zip,
  k573mcr.zip`. Their disc is in a `drmn9m` folder: their set is the JAB version,
  `drmn9m.zip`, which holds that same `gcd09jaa.u1` (ksys573.cpp lists it in both).

## What those ROMs are

Neither missing file is a dump of a chip; both are stand-ins MAME chose:

* **Cassette serials.** Every DS2401 `.u6` the launchers use (62 ROM entries in the
  table) is one of two placeholders: `01 02 03 04 05 06 07 0f` (CRC af09e43c, 17
  entries) and `01 07 06 05 04 03 02 d2` (CRC ce84419e, 45 entries), in the order the
  chip sends them -- family 0x01, a made-up 48-bit serial, a good CRC-8.
* **Upgrade titles' flash.** Every 29F016A ROM an upgrade title's save is preloaded
  from (14 entries: drmn4m, drmn6m, drmn7m, gtrfrk5m, gtrfrk7m, gtrfrk8m, pcnfrk7m, two
  each) is 2 MB of zeros but for 3-4 bytes: interleaved, the two chips' first 8 bytes
  are a 16-byte install header naming the game that is "installed". drmn4m's reads
  `GCA23 ... JAA` -- the DrumMania 3rd Mix its ERROR 194 asks for; drmn6m's `G*B05`
  (5th Mix), gtrfrk5m's `GEA24` (GF 4th Mix), gtrfrk7m's `GCB06`, pcnfrk7m's `G*B16`,
  drmn7m's / gtrfrk8m's their own JAA versions (the sets are JBA).

Sets made for other MAME versions need not carry them. So they are now in the tools:
`tools/s573_stage.py STANDINS` (hand-maintained, taken from illegalmp3's sets, each
matching the SHA1 in `dumps/mame573/ksys573.cpp`), copied into the resolver's table by
`tools/gen_s573_resolve.py`, which checks every one against the table's CRC32 and SHA1.

## Why the tester's sets lacked them

The tester's sets were MAME 0.289 **split** sets from mdk.cab (its drmn2m page lists a
334-byte `drmn2m.zip` with parent `pcnfrk2m.zip`). In a split set a clone's file that
is identical to one of its parent's (same CRC) is kept only in the parent's zip, and
every DrumMania set is a clone of a Percussion Freaks one (ksys573.cpp GAME() lines):
`pcnfrk2m` has `ge912aa.u6` (af09e43c) and `gn912aa.u6` (ce84419e), `pcnfrk4m` has
`gea25aaa.27m` (118fa45a) -- the very CRCs the logs report missing, from zips the
resolver searched (`pcnfrk2m.zip`, `pcnfrk4m.zip` are in its messages) but the user
did not have. Every Guitar Freaks set the launchers use is its own parent, so a split
GF zip is complete -- which is why all GF titles worked for them. 9th Mix: they had the
JAB set (`drmn9m`) and no `drmn9ma.zip`.

So the sets were not bad, only missing the parent zips MAME itself would need. The
placeholders and install-header ROMs this change builds are exactly the files a clone
shares with its parent, so a split DrumMania zip without its parent now works by drag
and drop; the cassette `.u1` dumps and the clone's own flash ROMs differ from the
parent's and are in the clone's zip. With the parent zips present, nothing is built.
The core reads `.zip` only, not the `.7z` downloads the site also offers.

## The rules

* **Stand-ins** (`s573_resolve.c standin_get`, twin `s573_stage.py standin_rom` /
  `Sources.rom`): a ROM no zip has, that is one of MAME's stand-ins, is built from the
  table -- and only if the built bytes have the table's CRC32 (the resolver checks
  again at launch; the stager checks CRC32 and SHA1). Order for a serial: the zips,
  then the title's ZS01 dump (unchanged), then the stand-in. The log says so:
  `made from the MAME set (the set has no ge912ja.u6: MAME's stand-in used)`;
  `drmn4m.sav: new save (..., flash preloaded with the previous game, as MAME does --
  the set has no gea25jaa.31m, gea25jaa.27m: MAME's stand-in used)`. The stager prints
  `not in your sets, so MAME's stand-in was used: ...`.
* **Other versions' zips** (`zip_sets`): after MAME's own places (the set, its parents,
  the ROM's own set, sys573, k573mcr) the resolver searches the zips of the set's other
  versions -- the sets with the same top parent in ksys573.cpp's GAME() lines
  (`tools/gen_s573_resolve.py`; at most 16 -- the largest family, gtrfrks, has 12 sets). ROMs are taken by CRC32 +
  size, so a sibling's copy is the same bytes. The stager already searched every zip.
  The error names them: `... is not in drmn9ma.zip, pcnfrk9m.zip, sys573.zip,
  k573mcr.zip or another version's zip (drmn9m)`.

This replaces the plan of seeding an upgrade title's save from the user's own
installed previous mix: MAME's preload is only the header, and building it exactly
needs no earlier install.

What it does not cover: a set missing a real dump (a cassette `.u1`, the BIOS, a
disc) still fails with the resolver's message.

## Evidence (job 995)

* RED: the a82b244 resolver (the test build the tester ran) in the new `bare` layout
  (every stand-in taken out of every zip) fails with the tester's own messages --
  `drmn2m.cas: ge912ja.u6 (CRC af09e43c) is not in drmn2m.zip, ...`, `drmn4m.sav:
  gea25jaa.31m ... is not in drmn4m.zip, ...` -- 0/17 titles; in the new `sibling`
  layout (a ROM two versions share kept in one of their zips) 14/17, failing drmn9ma
  with `gcd09jaa.u1 (CRC f73f2f6b) is not in drmn9ma.zip, pcnfrk9m.zip, sys573.zip,
  k573mcr.zip`, as in session 8.
* GREEN: the same 17 titles byte-equal in both layouts. illegalmp3's collection: 45/45
  byte-equal in split, merged, noserial, bare and sibling, 44/44 in asis and parent
  (gchgchmp's BIOS is only in other sets' zips there, reported as MAME would), 44/44
  staged folders untouched, the card reader ROM found. Dumps: 25-26/26 in all eight
  layouts.
* `standin:` 76/76 stand-ins built to MAME's CRC32 + SHA1, all 76 equal to the file
  in illegalmp3's sets; `serial:` 36/36 ZS01 serials out of their dumps equal MAME's.
* Notes: in `bare`, every item needing a stand-in says so, every ZS01 serial still
  comes out of its dump (it is tried before the stand-in).
* Mutations, on the dumps and on the collection, all RED with a check failing (a
  crash of the test no longer counts as RED: it exits 2): the six older ones,
  `S573_RS_MUT_NO_STANDIN` and `S573_RS_MUT_NO_SIBLING`. Host suites PASS.

## Later the same day: DrumMania 7th Mix (Ver. JAA), and naming the other version's disc

The tester's DrumMania 7th Mix attempt (session 22) used the power-up launcher
(`drmn7m`, Ver. JBA): its cassette files were made, but `drmn7m.chd: NOT MADE --
c07jca02.chd (SHA1 a81a35360933...) is not in drmn7m/ or pcnfrk7m/`, so no disc was
mounted and the game never read the CD (no disk-1 read in 358 s). MAME has two sets:

| | power-up (`drmn7m`, JBA) | original (`drmn7ma`, JAA) |
|---|---|---|
| cassette | `gcc07jba.u1` | `gcc07jaa.u1` |
| flash preload | `gcc07jba.31m/.27m` (header: 7th Mix JAA installed) | `gcc07jaa.31m/.27m` (header: G*B16, 6th Mix installed) |
| runtime disc | `c07jca02` | `c07jaa02` |
| multisession disc | `c07jda02` | `c07jba02` |

MAME keeps all four discs in `pcnfrk7m/`, which makes the two easy to mix up.

* `drmn7ma` now has its own launcher, `DrumMania 7th Mix (Japan, 2002).mgl`
  (tools/stage_573.py --mgl), and is in both tables. Like the power-up it is an upgrade:
  its save starts from its flash ROMs (stand-ins when the set lacks them).
* When a title's disc is missing, the resolver now names the launcher titles' discs it
  does find in the title's set and parent folders (`disc_hint`):
  `c07jca02.chd (SHA1 a81a35360933...) is not in drmn7m/ or pcnfrk7m/ -- found instead:
  pcnfrk7m/c07jaa02.chd is drmn7ma's disc (a different version of the game: use its
  launcher, or get this one's disc)`.

Evidence (job 998): RED on d1a9999 (no `drmn7ma` title; no hint for drmn7m, drmn7ma,
ddr3mj, ddr3mka), GREEN on the change; the tester's folder rebuilt (only `c07jaa02` and
`c07jba02` in `pcnfrk7m/`): the power-up launcher fails with the hint above, the new
launcher makes every item. New check `disc hint` (parent layout, each title's disc
taken away) and mutation `S573_RS_MUT_NO_DISC_HINT`.

Then (job 1000): the tester's screenshots show `drmn7m/c07jca02.chd` of exactly the
size of illegalmp3's copy (306,350,176 bytes, MAME's SHA1 a81a3536...), next to
`drmn7m.zip` -- so at session 22 the core did not see that file, or saw a different one
under that name. "is not in drmn7m/" cannot tell those apart. When a file with the
disc's name is there but is not MAME's, the message now says so (`disc_namesake`):
`... -- drmn7m/c07jca02.chd is there, but it is not MAME's c07jca02: its SHA1 is
<12 hex>..., a different dump or version`. Check: the disc-hint pass also puts another
disc under the title's disc name; mutation `S573_RS_MUT_NO_NAMESAKE`.
