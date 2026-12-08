# DIO RAM test BAD after an OSD Reset (2026-12-07)

DDR Solo Bass Mix, session-00052: an OSD Reset taken while a song was streaming was
followed by the boot-time memory check reporting **22G, 22H and 22J BAD**. 22H/22J/22G are
the Digital I/O board's three 8 MB sample-RAM banks (docs/2026-07-02-k573dio-ram-plan.md),
held in DDR3 behind `s573_ddram_arb`. A second reset, taken with no song playing, booted
clean. Review finding F (docs/2026-10-02-project-review.md) had listed this by inspection:
"s573_ddram_arb zeroes its outstanding-read count on reset while the DDR3 port is not
flushed".

## The log

| | boot test writes | DIO RAM wait | posted-write FIFO |
|---|---|---|---|
| first boot (97-155 s) | 0-0x1800000 in ~1 s per 8 MB | 0.0 % | never past 0, no overflow |
| after reset 1, taken with `ctrl=0002` (drain on, ring reads in flight) (613-631 s) | same pace | 32 %, then **96.6 %** | 935/1024 at the first sample, **OVERFLOWED (writes DROPPED)** |
| after reset 2, taken at the BAD screen, DIO idle (750-817 s) | same pace | 0.0 % | no overflow |

The CPU wrote at the same rate each time; after reset 1 the DDR3 side served the DIO
only rarely, so the writes overflowed and the reads stalled.

## Why

`psx/rtl/ddram.sv` (the PSX core's DDR3 master) has no reset input, and neither does the
DDR3 port, so beats and write bursts in flight go on across a core reset. The arbiter is a
monitor of that bus but reset its own bookkeeping:

* `rd_pend` cleared with beats still owed: the first beat back wraps it to 0xFFF. From then
  on it reads zero only part-way through a PSX burst, so the DIO is granted only at those
  moments: rarely, and with PSX beats still outstanding, so a DIO read takes a PSX beat and
  the PSX takes the DIO's.
* `wr_rem` cleared part-way through a PSX write burst: the same, for writes.
* `dstate` cleared with a DIO command waiting on the bus or a DIO read waiting for its beat:
  the command is dropped off the bus mid-wait (Avalon violation) and the beat goes to the
  PSX side.

## Fix (`rtl/s573_ddram_arb.v`)

* `rst` is unused. Every register starts from its power-up value.
* An op whose client lets go of its request before completion (the client was reset) is
  finished on the bus (a read's beat is consumed by the arbiter) but is not acked. A client
  that requests again straight out of its reset cannot take the old op's ack as its own.
* `rtl/k573dio.v`: the reset clears only `mem_rd_req`/`mem_wr_req`, not the address/data
  registers. Otherwise a write that is on the bus when the reset lands would become "write
  0 to word 0".

No change under `psx/`, `emu.sv` untouched.

## Benches

* New `sim/tb_s573_ddram_arb_reset.v`: the DDR slave and the PSX master are never reset; the
  arbiter and the DIO client are reset 1-2 or 10-40 clk_1x cycles at a time, about 100
  times, anywhere in the traffic. Checks: no DIO command accepted with PSX beats
  outstanding or a PSX write burst half-done (M1), PSX beats exact (M2), DIO reads exact
  (M3), final sweep and no lock-out (M4).
  Pre-fix RTL: **M1 501, M2 266, M3 127, then a DIO lock-out timeout**. Fixed: all 0.
  Mutations, each RED: acking abandoned ops (M3 2), counters cleared by rst (M1 585,
  M2 317, M3 127), dstate cleared by rst (M1 464, M2 359, M3 114, timeout).
* `sim/tb_s573_dio_mux_seam.v` reset its DDR model (dropping beats in flight) and its PSX
  master on the core reset, which neither has in hardware. Made faithful: the old arbiter
  fails it (9301 FAIL lines, beats crossed between the PSX and both DIO clients); the
  fixed one passes.
* Full suite 84/84 (job 885).

## Hardware check

Play a song in ddrsbm (or any MP3 title). Mid-song, open the OSD and Reset. The boot
memory check must show 22G/22H/22J OK, and the log's `dio:` lines must show no
`OVERFLOWED` and `dio_wait` near 0 % during the test.
