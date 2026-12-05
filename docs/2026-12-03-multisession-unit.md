# The Multisession Unit (GXA25-PWB(A)) -- what it is, what needs it, what to build (2026-12-03)

Question: DrumMania 4th Mix and later stop at "Multisession unit not found" / "Please
call attendant". MAME gets past it with a cheat. Emulate the unit, or bypass it?

## Sources read

- MAME `ksys573.cpp` (machine configs, ROM sets), MAME `k573msu.cpp` (GitHub master:
  PCB notes only, empty device), MAME cheat XMLs (T7 `bemaniMAME/cheat`).
- psx-spx `konamisystem573.md`: "Multisession unit (GXA25-PWB(A))", "Serial port
  cartridges" (GX883-PWB(D), GE949-PWB(D)A/B), SIO1 on the cartridge slot.
- D. Britten, "The Almost Definitive Guide to Session Mode Linking" (cabling, which
  mixes need the hub).
- The game: drmn5m's program (2nd PS-X EXE in its installed GAME.DAT, load 0x80010000,
  `local/re/drmn5m_game.dat` + 0x60000), disassembled.
- The unit: its boot flash `flash.20t` (in every drmn4m+ non-merged zip, CRC b70c65b0 =
  MAME's) and its application `GXA25PWB.EBF` (on the multisession disc, b05jba02,
  248,176 bytes, header "SERVER_V0100"). Copies in `local/re/msu/` (not committed).

## Findings

1. **What it is.** A separate computer: Toshiba TMPR3927 (TX39/H MIPS), Xilinx XC2S200,
   audio decoders, two PC16552D dual UARTs, its own ATAPI CD drive and PSU, up to four
   daughterboards (stereo DAC, RCA in/out, mini-DIN RS-232) (k573msu.cpp, psx-spx). It
   plays the backing tracks (`B###__BK.DAT` etc. on its own disc) and routes audio
   between linked cabinets.
2. **How the 573 reaches it: SIO1, at 115200 baud.** psx-spx: each 573 connects over
   RS-232 through the security cartridge's "network" port; that port is SIO1 TX/RX
   (and DTR/DSR) through an isolated transceiver on GE949-PWB(D)A. In drmn5m, the
   serial driver's base pointer is 0x1f801050 (data at 0x800e4ee4); it programs
   SIO1_MODE = 0x4e (8N1, x16), SIO1_CTRL = 0x837, SIO1_BAUD = 0x204cc0 / rate
   (0x8009f958-0x8009f998), and the link is opened with 115200 (0x80092844), then
   message handlers are registered by type (0x80094398 calls).
3. **The protocol is framed packets.** The unit's bootloader and application are built
   from `slipdrv.c`, `dgram.c`, `packet.c`, `server.c`, `bserver.c`, `mbuf.c` (strings in
   flash.20t / GXA25PWB.EBF): SLIP-framed datagrams. The game side logs as "[SSNCTRL]".
   Not documented anywhere; both ends of it are in hand as code.
4. **The unit's software is all dumped.** flash.20t is only a bootloader ("GXA25
   BOOTLOADER(Feb 13 2001)"): FPGA config, UART and DSP checks, then it loads
   `/GXA25PWB.EBF` from HD or CD. The application is on each mix's multisession disc.
   Both are big-endian (flash dumped with each 16-bit word byte-swapped). The EBF
   touches TX3927 on-chip registers (0xfffexxxx) and about six external windows
   (0xb000-0xb040xxxx: UARTs, FPGA, DSP, IDE).
5. **What needs it.** MAME fits k573msu to drmn4m / drmn9m / drmn10m configs only, and
   the cheat files have "Skip Multisession Unit Error" for drmn4m, 5m, 6m, 7m, 7ma, 8m,
   9m, 10m and pcnfrk4m -- no Guitar Freaks set. GF 5th's disc carries the same session
   strings ("Multisession unit not found." etc.), so GF talks to the unit when present,
   but neither MAME nor the session guide needs it for GF to boot. The session guide:
   DM 4th (possibly 3rd) and later "won't even boot without a multisession hub".
   Percussion Freaks (Asia) generally ran without one (PF 7th/8th credits on the
   SuperStation One); pcnfrk4m has a cheat but a PF 4th credit was also played --
   which set that was is not recorded.
6. **What the cheat does (drmn5m).** One NOP on `beqz` at 0x8003baf8 (flag at
   0x801d8800+0x2144). drmn7m/8m/9m/10m add a second NOP and a forced branch
   (`10000017`) elsewhere -- more than one place in the game checks the unit.
7. **The core today.** `psx/rtl/sio.vhd` (SIO1) is a register stub: no shifter, no
   FIFO, no IRQ; patch 0024 forces DSR = 1 for cassette presence. So the game's bytes go
   nowhere and nothing ever answers. The core already runs a TX39/H interpreter on the
   HPS for the White I/O reader (`support/s573/s573_wio_cpu.c`, big-endian, same CPU
   family as the TMPR3927).

## Options

| | what | accuracy | FPGA area | effort / risk |
|---|---|---|---|---|
| A. Patch the game (MAME's way) | per-set code patches, at stage time or by a fabric patch-on-fetch | game code modified; test menu still says "not found" | 0 (stage) / ~100 ALM | small; per-version addresses (cheat XMLs); flash/disc checksums may object |
| B. Virtual unit, HLE | real SIO1 UART in the fabric + byte pipe to the HPS + a C responder for the unit's side of the protocol | game unmodified, sees a unit on its serial port | UART + FIFO, small | medium; protocol must be read out of game + EBF |
| C. Virtual unit, LLE | as B, but the HPS runs flash.20t + GXA25PWB.EBF in the TX39 interpreter, with models of the TMPR3927 on-chip devices, PC16552D, ATAPI drive (multisession disc), FPGA and DSP registers | Konami's own unit software answers | same as B | large; the XC2S200 logic and DSP interface are undocumented and would be inferred from the EBF |

Full hardware emulation of the unit in the fabric is not an option (a second MIPS
system, an FPGA's worth of logic and audio decoders).

## Recommendation: B, built so it can grow into C

1. **SIO1 as a real UART** (new psx_patches entry): TX/RX shift registers, the PS1
   FIFOs and status bits, baud reload, IRQ 8, per psx-spx's SIO1 chapter. This is PS1
   hardware the core lacks; it is needed by every option except A.
2. **Byte pipe SIO1 <-> HPS** and a logger (115200 baud = 11.5 KB/s). First build only
   logs and answers nothing: on hardware it records the game's own bring-up bytes,
   which settles framing and the first request before any responder is written.
3. **Responder on the HPS** ("virtual multisession unit"): read the request handlers
   out of server.c/packet.c in the EBF and the "[SSNCTRL]" client in the game; answer
   as a unit with a good drive, the right disc and no partner cabinets. Where the game
   asks about the unit's disc, answer from the real multisession disc (the user has
   every one; stage it with the title).
4. Benches: the host test suite replays the logged game traffic against the responder;
   RED = today's core (no answer -> "not found"), GREEN = the responder.
5. Session play between cabinets and the unit's audio path stay out of scope (one
   machine); solo music remains the 573's own MP3.

If the responder keeps growing, step 3 can be replaced by C without touching steps 1-2.
A (patching) stays available as a fallback for any single set that defeats B.

## Area budget: the unit, Analog 573 and Guitar Freaks / DrumMania SNAC (2026-12-03)

The owner's roadmap keeps three more features in this bitstream: this unit, Analog
System 573 support, and SNAC controllers for Guitar Freaks / DrumMania. Measured
costs, from fitted builds (HDMI + analog video, all corners met):

| build | ALMs | what it adds |
|---|---|---|
| job 657, `db97ddd` (2026-11-07) -- common base | 35,993 (86 %) | |
| analog-ddr-wip, job 715 (2026-11-12) | 36,347 (87 %) | Analog 573 DDR (CD-DA, track table, GX700 I/O): **+354** |
| job 763, `ca54cf7` (2026-11-29) -- current | 36,165 (86 %) | PS1 pads on SNAC: **+172** |

| branch msu, stage 1, jobs 806/807/811 (2026-12-03) | 36,455 / 36,432 / 36,463 (87 %) | SIO1 + the cable to the HPS: **+290** (measured; synthesis: sio 283 LUTs, link 124 LUTs, FIFOs in two M10K) |

Device: 41,910 ALMs. Still estimated:
- Guitar Freaks / DrumMania pads on SNAC: new rows in `s573_snac_map.v` for the
  PS1/PS2 instrument controllers (the poller is shared): **~50-150 ALMs**.

Projected total: 36,455 + 354 + ~150 = **~37,000 ALMs (88 %)**, about 4,900
ALMs free. ALMs are not the tight resource; placement timing is: the pll_hdmi setup
path already misses on some placement seeds (STATUS, job 763), so every one of these
builds keeps the existing practice of trying several seeds. If that margin closes,
the first place to look is the HDMI scaler path, not these features -- and the
savestate entity, which still fits at ~470 ALMs with SS_ENABLE off (jobs 806/807:
`savestates:isavestates` 470-474 ALMs) and whose removal the owner asked for on
2026-11-02. Stage 1's seeds 11, 7 and 3 missed only on pll_hdmi (-0.255 / -0.041 / -0.197 ns),
as 6 of 10 seeds did for the SNAC builds; seed 5 met every corner (setup +0.100,
hold +0.078 ns, job 811) and is the one on the card (job 814, read back).

## Stage 1 on the test machine (2026-12-04, session 19)

DrumMania 5th Mix, booted from its flash install, left at "Multisession unit not
found", then Test mode -> Multisession unit check. The monitor saw:
- SIO1 opened 71.3 s into the session: DTR = 1, RTS = 1 (so CTS = 1 through the
  cartridge's RTS-CTS loop).
- One kind of frame, once a second, 438 of them, no other traffic:
  `C0 | 00 01 | 02 0A 'G' 'E' 'A' '2' '5' 'J' 'A' 'A' X1 01 | FCS-lo FCS-hi | C0`
  with X = 1, 2, .. F, 0 (a sequence nibble). The FCS is PPP's FCS-16 (RFC 1662):
  every frame has the residue 0xf0b8.
- Game side: 0x80091ee4 builds it -- type 02, length 0A, sprintf("%5sJAA", "GEA25")
  (0x5da selects GEA25 / GCA26 / GCA12, the session families), (0x9a0 << 4) |
  0x9a4, 1. 0x8009aac4 adds the header: byte 0 = 0, byte 1 = (own id << 5) |
  destination mask; before the unit assigns an id that is 00 01 (to the unit).

## Stage 2: the unit's server (s573_msu.c), from GXA25PWB.EBF

The unit's main loop (0x80000ab4) takes one datagram from a cabinet port, finds the
client (ids 1..4 = the unit's ports 0..3), and hands each message to the handler for
its type (table 0x80012de8). A client that has not registered is heard only for 02
and 20. A second loop (0x80000bb8) runs every reply generator (table 0x80012e78)
for each client and sends what they produce as one frame per client (flushing early
when the 0x40-byte buffer fills).

| in | handler | reply | generator |
|---|---|---|---|
| 02 len id | 0x80001238: a changed id resets the client (0x80000cec) and adds it to the members (0x80000e54: mask, generation +1, every client told) | 03 <client id> | 0x80001328 |
| 04 a b | 0x800014b0: queue (5 deep) | 05 b <client a's id, b bytes> | 0x80001568 |
| 06 len data | 0x8000110c | 07 len data (echo) | 0x80001194 |
| 1e | 0x80001048 | 1f | 0x80001098 |
| 20 | 0x8000250c | 21 04 <status, 32-bit LE>, 0 = good | 0x80002518 |
| -- | -- | 01 <generation << 4 | members>, four times per change | 0x800013d4 |

The frame header the unit sends: 0, (0 << 5) | (1 << client id) (0x80003240). The
game's sequence nibble makes every second's 02 a changed id, so every second the
cabinet is re-registered, the generation moves on, and four 01 notices follow --
the keep-alive. The game's 01 handler (0x80094e68) re-arms a timer per member only
when the generation nibble changes (60 ticks for itself, 90 for others); its
03 handler (0x80094f4c) takes the client id as its own (0x8009abb8).

Not answered yet, logged with their bytes: 0x40-0x68 (session play, the backing
tracks) and the default handler's types. One cabinet alone should not need them;
the next log says.

Firmware only: `s573msu.cpp` attaches the cable for the sets whose MAME machine has
the unit and that MAME has to cheat past (drmn4m..drmn10m, pcnfrk4m), by the CD
image's name; other titles keep the plain monitor. Host test `make -C
support/s573/tests msu`: the captured frames in, the replies byte for byte (expected
values computed separately from RFC 1055 / RFC 1662); MSU_TEST_RED (no unit) fails.
Not modelled yet: the unit's self-check (status is reported good) and its disc --
the real unit reads `GXA25PWB.EBF` and `VER001.DAT` from the multisession disc.

## Stage 2 on the test machine (2026-12-05, session 20) and the stream

Still "Multisession unit cannot be recognised. Check the unit's power and the
communication cable." The log: the unit's 03 + 01 answers went out and the game took
them -- its next frame came with sender 1 (header 00 21): it had its id. That frame
was `ff 00 00 0c 04 01 0a 04 02 0a 04 03 0a 04 04 0a`, sent 323 times, unanswered:
a segment of the unit's reliable stream (seq 0, ack 0, 12 bytes) carrying four 04
requests (the id of cabinets 1-4). Stage 2 had no stream. Also seen: 13,783 empty
frames (header + FCS, 00 21 cc 3f), ~55 a second -- the game's datagram flush with
nothing in it; the unit takes them as a sign of life.

The stream (GXA25PWB.EBF, ctx+0x1928): segment = ff, seq, ack, len, data. 8-bit
sequence numbers, a 0x40-byte window, 8 segments in flight (ring at +0x3c), RTT
smoothing (srtt += d>>3, rttvar += (|d|-rttvar)>>2), RTO = srtt + 4 rttvar clamped
to 400..8000 and used >>3 -- 50 ms to 1 s at the unit's 1 ms tick (timer 0 compare
0x4073 = 16,500 counts, set by the bootloader at 0xbfc00354 and again by the EBF at
0x80010fc4); on a timeout RTO doubles and the sender goes back to the oldest
unacknowledged byte; ten timeouts in a row drop the cabinet (-9 -> 0x80000c2c). A
cabinet silent for over 10,000 ticks (10 s) is dropped too (0x80000994). The 05
answers go into the stream, so the unit's reply here is one frame:
`00 02 | ff 00 0c 30 | 05 0a <cabinet 1's registration> | 05 0a <10 x 00> x 3`.

The log is quieter: a run of identical frames is one line plus a count, the cable
line is said once (session 20 lost 27,920 log lines to the per-byte dump and the
repeated "cable attached" while the core held reset).
