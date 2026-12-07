# The MP3 descramble scheme follows the title (2026-12-07)

The OSD option **573 MP3 Descramble** (O[101]: Default / DDR Solo Bass Mix) is gone.
MiSTer_System573 sets the scheme from the launched title, as MAME's machine config does.

## Source

MAME `ksys573.cpp`: the `ddrsbm` machine config calls `m_k573dio->set_ddrsbm_fpga(true)`;
no other config does, and only `GAME( 1999, ddrsbm, ... ddrsbm, ...)` uses that config.
In `k573fpga.cpp` the flag selects `decrypt_ddrsbm` over `decrypt_default`, forces key3 to
0 at the start of each stream, and runs the decode counter the Solo Bass Mix way. On a
board it is the bitstream the game uploads to the DIO's FPGA that decides it.

## How

* `tools/gen_s573_resolve.py` marks each title whose GAME() machine config (or a config it
  builds on) calls `set_ddrsbm_fpga(true)` -- today exactly `ddrsbm` -- in
  `support/s573/s573_titles.inc`.
* MiSTer_System573 knows the title from the launcher (`s573resolve.cpp`, the same lookup
  the launch-time resolver uses, so staged files and MAME files alike) and sends the flag as
  `CMD_573_CTRL` word2 bit0 on every exchange (`s573mp3.cpp ctrl_exchange`). That bit was
  reserved for this in the mailbox from the start (`s573_hps_ext`). A core reset clears
  `ctrl_flags` in the fabric; the exchange right after the reset, and every poll's closing
  exchange, put it back.
* `rtl/emu.sv`: both `cfg_ddrsbm` connections (k573dio via system573_top, and the mailbox's
  own MP3CFG echo) and the status echo take `mp3_ctrl_flags[0]`. A change of the bit moves
  k573dio's config epoch, so the HPS re-reads its key schedule (the existing guard against
  noise-with-green-counters). Status bit 101 is unused now.

Upgrading needs both the new `.rbf` and the new MiSTer_System573: an old binary sends bit0 = 0,
so Solo Bass Mix's music would be descrambled with the default scheme (noise).

## Evidence

* `sim/tb_s573_ddrsbm_auto.v` (job 875): the real `s573_hps_ext` and `k573dio`, wired as
  emu.sv, driven over the SPI protocol. bit0 = 1 reaches the streamer, moves the epoch and
  is echoed in MP3CFG word8; drain on/off leaves both alone; a core reset clears it and the
  next exchange restores it (epoch moves); bit0 = 0 gives the default scheme. RED with
  `DDRSBM_OSD=1` (the OSD wiring, left at default): 7 checks fail.
* `sim/check_emu_ddrsbm.py` pins emu.sv to that wiring; RED on the previous emu.sv.
* Full sim suite 83/83; host: the resolver test checks the flag is set for ddrsbm only.
