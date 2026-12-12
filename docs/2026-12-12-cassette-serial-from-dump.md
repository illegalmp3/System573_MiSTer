# A cassette's serial read out of its ZS01 dump; DrumMania 9th Mix JAB (2026-12-12)

## The report

A user of the core reported Cassette Error on DrumMania 2nd, 3rd, 4th, 6th and 9th Mix
(and on Guitar Freaks 11th Mix until 10th had been run), all staged by drag and drop.
Their session log (DrumMania 2nd Mix):

    s573resolve: drmn2m.u1: NOT MADE -- gn912ja.u6 (CRC ce84419e) is not in drmn2m.zip, pcnfrk2m.zip, sys573.zip, k573mcr.zip
    s573resolve: drmn2m.cas: NOT MADE -- gn912ja.u6 (CRC ce84419e) is not in ...
    s573ctl: index-5 file ../usb0/games/System573/drmn2m.cas: cannot open
    s573mp3: zs01: .u1 max_byte=0 ...

The resolver's ZS01 recipe takes the cassette dump (`gn912ja.u1`) first and its DS2401
serial (`gn912ja.u6`) second. It failed on the second, so the user's zip was found,
read, and held MAME's ZS01 dump; only the 8-byte serial with MAME's CRC was missing.
With no cassette image the game sees an empty slot (the 1-Wire probe at 37 s gets no
answer) and stops at Cassette Error.

## Why a set can lack it

MAME ships each cassette's DS2401 serial as its own `.u6`, marked BAD_DUMP. Across
illegalmp3's whole MAME collection there are only three distinct `.u6` contents
(`d2 02 03 04 05 06 07 01` in 75 sets, `0f 07 06 05 04 03 02 01` in 25, one other):
stand-ins, which other MAME versions' sets need not carry the same way.

## The serial is in the ZS01 dump

Every ZS01 game-cassette dump (140 bytes) holds its serial at byte 68, in the order the
chip sends it -- family 0x01, 48-bit serial, CRC-8 -- and the `.u6` is those 8 bytes
reversed: 53 of 53 ZS01 dumps in the collection; all three stand-ins and MAME's own
board ID (`digital-id.bin`) are well-formed records (family 0x01, valid CRC-8). The
stager's ZS01 check has always looked for the serial inside the dump.

So `s573_resolve.c serial_get()` (twin: `tools/s573_stage.py serial()` /
`serial_from_dump()`): when a title's ZS01 game serial is not in the zips with MAME's
CRC, it is read out of that title's ZS01 dump -- only if the dump is a ZS01 (response
to reset, command key) and the 8 bytes are a well-formed record. Used for the ZS01
recipe's serial, the `.u6` item and a two-cassette `.cas` pack's game serial. The log
says when it happened ("the cassette's DS2401 serial read out of its ZS01 dump").

Not recoverable this way: an X76F041/X76F100 cassette's serial (no dump holds it) --
DrumMania 2nd/3rd Mix's install cassette, and the titles job 993's `noserial` layout
reports incomplete: ddr3ma, ddr3mj, ddr3mk, ddr3mka, ddrs2k, ddrsbm, dsem, dsfdct.
(Superseded the same day: every `.u6` the launchers use is one of MAME's two placeholder
serials, now built from the table when a set lacks it --
`docs/2026-12-12-mame-standins-and-sibling-zips.md`.)

## DrumMania 9th Mix JAB

MAME has two 9th Mix sets: `drmn9ma` (Ver. JAA, already supported) and `drmn9m`
(Ver. JAB). Only the first had a launcher, so a user whose set is `drmn9m` had nothing
to drag and drop. `drmn9m` now has its own launcher (tools/stage_573.py --mgl) and is in
both tables. Like Guitar Freaks 10th Mix JAB, the launcher installs from the runtime
disc (`d09jaa02`, the same disc as JAA); MAME's JAB upgrade disc (`install`,
`d09jab01`) is not used by any launcher yet.

## Evidence (job 993)

* RED: the v0.5.0 resolver in the new `noserial` layout (every ZS01 serial taken out of
  the zips) fails each ZS01 title with the user's message; it does not know `drmn9m`.
* GREEN: `noserial` 37/37 titles byte-equal to the stager's reference made from the
  complete set (8 X76 titles reported incomplete, as they must be); illegalmp3's
  collection 45/45 byte-equal in asis, parent, split, merged; staged folders untouched.
* `serial:` 36/36 ZS01 serials read out of their dumps equal MAME's `.u6`.
* Mutation `S573_RS_MUT_NO_SERIAL` RED; the five older mutations still RED. Host suites
  PASS.
