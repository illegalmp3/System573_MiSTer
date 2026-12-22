# Digital I/O MP3 board: a second model from 987123879113's MAME `bemani` branch

2026-12-15. illegalmp3 asked for 987123879113's newer Digital I/O model to be added
next to the one the core has (the MAME model, tried and tested), with an OSD switch
between the two -- as was done for the Board model (branch mp3-board).

## Sources

* **A = the model the core follows today.** Mainline MAME `src/mame/konami/k573fpga.cpp`,
  `k573dio.cpp`, `src/devices/sound/mas3507d.cpp`. Checked 2026-12-15 by blob id:
  these files are byte-identical in mame0285, mame0289 (the newest release, 2026-07-30)
  and master (3fbae46, 2026-12-15). `k573fpga.cpp` last changed in 0.270 (Aug 2024,
  spicyjpeg's Solo Bass Mix decryption); `k573dio.cpp` / `mas3507d.cpp` last changed
  in 0.278 (Jun 2025), and that diff only ports them to the new sound API
  (`add_route` to one speaker, `sound_stream::put`). Nothing in 0.289 touches the MP3
  path.
* **B = the new model.** github.com/987123879113/mame, branch `bemani` (head aa81616,
  2025-06-24; last merge of mainline 2025-02). Its 573 commits, by AUTHOR date:
  * 2024-05-01 d8447d48 "konami/k573dio: Complete rewrite after hardware testing and
    more research" (k573fpga.cpp/.h deleted, folded into k573dio.cpp)
  * 2024-05-01 55870b15 "sound/mas3507d: Expose SOI and CRC ERROR information"
  * 2024-05-01 61132e92 "konami/ksys573: Implement sound enable registers"
  * 2024-05-01 089ff68d k573dio networking (cabinet link) -- not in scope
  * 2024-05-03 e9736f4d "Reset MP3 stream when appropriate to clean up playback"
  * 2024-05-06 e4026b12 "Fix GFDM games"
  * 2024-10-12 1f8d516b "Use new decryption algorithm for MP3s"
  None of these is in mainline. So the branch is older than 0.285 by date, but its
  Digital I/O model is newer than mainline's (which has not changed in behaviour
  since 0.270).
* ArcadeDuck (StillJC, dev branch) follows B for the end of stream; it is how B was
  found. Its code is GPL-3.0-only and is NOT copied here.

## Decryption: no difference

B's `decrypt_common` / `decrypt_default` / `decrypt_ddrsbm` are character-for-character
A's (bit-swap tables, key2 rotate on key1 bits 14^15, key1 rotate, key3++; Solo Bass Mix
uses key1 alone and rotates it left). k573_mp3dec.v and s573_descramble.c stay as they
are. The only key difference is WHEN keys are (re)loaded -- see B7.

## Behaviour differences (B relative to A)

Register offsets are within 0x1f640000. "sbm" = the Solo Bass Mix FPGA program
(A: set_ddrsbm_fpga(true); B: detected from the uploaded bitstream's CRC32 0xc0d58bca --
the core already knows the title, s573_resolve.c).

**Counters and status (RTL, k573dio.v) -- stage 1**

| # | Item | A (core today) | B |
|---|------|----------------|---|
| B1 | sample counter source | armed at the first frame sync after a reset/setup write; then +1 per PCM sample drained | +1 per I2S SOI (one per output sample, decoded or silent) while `enabled` |
| B1a | counter enable | `synced` flag, set by the first frame sync | `enabled` / `wait_sync` pair: a decode failure (MAS CRC error) clears `enabled` and sets `wait_sync`; a frame sync with 0xae bit 15 set re-enables. Power-on: enabled=1, wait_sync=1 |
| B1b | counter reset | 0xcc write, any setup write (a0-a6, a8, ea, ec) | 0xcc write, and (not sbm) 0xae writes that newly set both bits 13 and 14. Setup writes do NOT reset it |
| B1c | 0xcc write | zero + disarm | zero; not sbm: `enabled` = the stream status (0xae bit 12); sbm: keeps running |
| B1d | 0xca read | high word of the latch taken by the last 0xcc read | live high word; sbm: 0x7654 |
| B1e | 0xcc read | live low word, latches 32 bits | live low word, `last` = counter |
| B1f | 0xce read | live - reference | counter - last (16 bits), then clears the LOW 16 bits of both counter and last |
| B1g | SOI gate | -- | 0xe8 bit 13 (MAS3507D DAC output / CLKO) = 0 stops SOI, so the counter stops |
| B2 | frame counter 0xa8 | reset by 0xae bit 15 1->0 and by any setup write | reset by 0xae bit 15 1->0 only |
| B3 | mpeg_status 0xaa | {0, PLAYING, IDLE, DEMAND} | {1 (ENABLED, always), PLAYING, CRC_ERROR, DEMAND}; power-on CRC_ERROR=1 |
| B4 | reads before the FPGA is configured | registers live | every register below 0xf0 reads 0xffff until the bitstream is in |
| B5 | unmapped reads | 0x00/04/06/0a = 0, 0x02 = 1, rest 0 | 0xffff (0x80-0x9f, 0xd0-0xdf 0x1234; 0xc6/c8 0x7654 -- same as A) |
| B6 | 0xa0/a2/a4/a6 reads | the written start/end | 0xa0/a2 = the LIVE stream address; 0xa4/a6 mirror 0xae (psx-spx agrees on both) |

**Stream (RTL k573_mp3stream.v + HPS s573mp3_core.c) -- stage 2**

| # | Item | A | B |
|---|------|---|---|
| B7 | setup writes | any of a0-a6/a8/ea/ec re-arms: cur <- start, keys <- written values, counters reset, decoder flushed | 0xa0/a2 set the live address; 0xa4/a6 the end; key writes set the live keys (sbm: a key1 write zeroes key3, key2/key3 writes are ignored). Nothing else happens |
| B8 | end of stream | cur >= end: stop; 2N-1 bytes of an N-word window | cur == end and both bytes of the last word sent: the FPGA clears 0xae bit 14 ITSELF and flags has_ended; 2N bytes |
| B9 | stream status 0xae bit 12 | bit14 && start <= cur < end | bit14 && (cur != end or a byte still buffered) && !has_ended |
| B10 | enable edges | either of bits 13/14 changing flushes the decoder | either falling flushes the decoder and clears has_ended; rising does not |
| B11 | fetch gate | -- | 0xba bit 15 = 0: the stream reads zeros |
| B12 | MP3 mute | 0xf4 bit 15 (DAC) | output gain 0 when 0xe8 bit 13 = 0, or 0xae bit 13 = 0, or the main board mutes it |

B13 "Implement sound enable registers" (ksys573 61132e92) puts SPU enable on 0x1f400000
bit 5, external audio on bit 6 and the amplifier on bit 7. psx-spx and 573in1
(registers573.h) -- both from real boards -- have bit 5 = amplifier, bit 6 = external,
bit 7 = SPU DAC, which is what s573_io.v does; and DrumMania 5th Mix never sets bit 5
(ArcadeDuck's trace), so B's assignment would silence it. Not adopted: the hardware
sources rank above it. B's mirror of the board every 0x100 over 0x1f640000-0x1f67ffff is
not modelled either (no game is known to use a mirror).

## Mapping onto the core

The core does not run a MAS3507D: the HPS decodes with minimp3 (s573mp3.cpp) and the
fabric drains the PCM. B's MAS events map as:

* SOI -> `pcm_sample_tick` (one per drained sample). A drained sample of silence is an
  SOI too; an underrun replays and still ticks (s573_mp3_pcm.v), as B's MAS clocks SOI
  through silence.
* frame sync(1) -> `dec_frame_sync`.
* CRC error(1) -> `dec_frame_idle`. The HPS raises it only when the window is spent
  (s573mp3.cpp: "bytes not loaded yet" is a wait, not a failure -- the game streams the
  song in while it plays, and B's MAS never sees bytes before they are written). B's
  MAS also raises it on a corrupt frame; the HPS has none to report (minimp3 resyncs).
* CRC error(0) -> the next `dec_frame_sync` (B's fill_buffer sends crc 0 then sync 1).

## Switch

OSD `O[126]` "573 MP3 Board: MAME (bemani),MAME" since 2026-12-21, when illegalmp3 made
the bemani model the default (it was `O[125]`, MAME first, in the test builds; a new bit, so a
setting saved by one of those cannot pick a model) (status[124] held the withdrawn
Announcer option, so an old .cfg could have it set; 125 had never been used).
MAME = everything exactly as before this option: every B behaviour is gated by `mp3_model_b`, and
A must stay bit-identical -- each stage's benches run under both settings, and the
existing benches (all A) must stay green untouched.

## Done, and what is not modelled (2026-12-15)

* Stage 1 (5f8af08) and stage 2: B1-B10 and B12 behind `mp3_model_b`.
  - fabric: k573dio.v (counters, status, readbacks, has_ended, the narrower re-arm,
    the mute), k573_mp3stream.v (2N, the B status rule, `busy`), emu.sv (the credit
    rebaselines on the start/key write count in B, not on every config epoch -- an end
    or enable write must not drop credit, or cur falls behind and never ends).
  - HPS: s573mp3_core.c (re-arm on a start/key write, from cfg_b8; an end write moves
    the end; an enable fall drops the decoder input and decoded audio and credits all
    that was pulled -- the FPGA had fed it), s573_descramble.c (2N), word 8 bits 15:8.
* Not modelled: B11 (0xba bit 15 fetch gate -- the HPS reads the DRAM itself; a game
  that streamed with it clear would play here and be silent in B), the 0xb0-0xbe RAM
  peeks (read 0xffff), B's `cur != end` (the core keeps `cur < end`: they differ only if
  an end is written below the live address), B13 and the mirror (above).
* Benches: tb_k573dio_bemani (both models; GREEN, RED under each of 10 MB_MUT_*),
  host T30-T32 (RED under S573_MUT_B_NO_FALL_FLUSH, _B_END_REARM, _NO_2N1); the suite
  is otherwise unchanged (model A everywhere).

## Stages

1. B1-B6 in k573dio.v (counters, status, readbacks). Benches: tb_k573dio_bemani (each
   row above, GREEN under B), RED under a mutation per row; the whole suite unchanged
   with the switch at A.
2. B7-B12 (+B13) in k573_mp3stream.v and the HPS core, the HPS learning the switch from
   CMD_573_MP3CFG word 8. Host tests + benches as in stage 1.
3. One bitstream + firmware with both, the OSD switch, A/B on hardware (ddr4mp,
   ddrextrm, ddrsbm, a GF and a DM title).

## Hardware round 2 (2026-12-16, build 22449f1) and the DIO trace (2026-12-17)

ddr4mps in B: previews play once or twice and stop; AM-3P's arrows pause 1-2 s near the
end and resume while the music runs on; sync improved but still slightly early (more
GREATs than in A). In A: from the third preview loop on, each loop starts with a short
stutter. dm10 / gf11 in B: no problems noted.

From the s573mp3.log of that session (epochs = cfg_epoch steps): in A each preview loop
is a full rewrite (+7: start, keys, end, enable); from loop 3 a +4 burst (end writes)
arrives 0.2-0.3 s before the +7, and A re-arms on it -- the stutter. In B, after loop 2
only the +4 burst came (end rewritten to the same value, no start/key write, so no
re-arm by B7) and the +7 never followed: the preview stopped. Why the game skipped the
full rewrite needs the register traffic, which the HPS log does not have.

So the DIO event trace from the mp3-board branch (69579f5, 2026-12-09) is ported here,
gated off (`S573_DIO_TRACE`; a debug probe): rtl/s573_dio_trace.v, read out over
CMD_573_DIOTRACE = 0x64 (0x65 is CMD_573_NPU on this branch), printed by s573mp3.cpp
when hb=1. Changes from the board-model version: the window also opens on end writes
(0xa4/0xa6) and 0xae writes; 0xaa (bits 15:13) and 0xa4/0xa6/0xae reads are kept
change-only outside the window too (a preview loop is ~10 s); kind 4/5 are the
streaming bit (0xae bit 12) up/down; kind 6 is END (B's has_ended rising) instead of the
board model's DAC mark; state = {model B, counter held, streaming, has_ended}.
Bench: tb_s573_dio_trace (model B preview, then A; `DIOTRACE_RED=1` RED);
tb_s573_hps_ext P17 (the 0x64 read-out; RED with a dead read port).

### Trace result (session 79, 2026-12-17: ddr4mps, MAME then MAME (bemani))

* **AM-3P freeze (B).** At trace 229712 ms the counter stopped at 47086 and stayed held,
  with a frame sync releasing it and an IDLE stopping it again every frame, until END at
  231153 ms: 1.44 s, 56 frames. The HPS sends IDLE when its decoder runs dry, which is
  ~1.46 s (the PCM ring) before that audio plays; B's k573dio stops the counter on IDLE
  (CRC error). In bemani's mas3507d.cpp the CRC error comes from fill_buffer, which runs
  only once the previous frame's samples have all gone out -- at the end of the audio.
  The same 56-frame stop is at the end of every DM10 and GF11 song in sessions 80/81
  (charts end earlier there). Fix (HPS): in B, s573_core_no_frame_at_end() sends no
  IDLE; s573_core_song_end() (ring drained) sends one. A unchanged. Host T34, RED under
  S573_MUT_B_IDLE_EARLY.
* **Previews (B).** The game restarts a finished preview by rewriting a0-ec only (no
  0xae write). A re-arms on that (cur reloads, bit 14 still set): seamless loops. B ends
  the stream (has_ended, bit 14 cleared -- bemani d8447d48, "after hardware testing"),
  so the rewrite starts nothing; ~8.7 s later the game falls back to a full 0xae
  stop/start and the preview plays once more. B reproduces bemani's code here; whether
  bemani MAME's ddr4mps previews also stop is to be checked (illegalmp3 will run it).
  Not changed until then.
* **Counter release after streaming starts** (STRM+ -> REL): A 41.6-46.3 ms (28 starts;
  songs 42.5 / 43.4), B 21.6-26.2 ms (9; songs 25.3 / 25.3). B starts the counter
  ~18-20 ms sooner. Whether the music also starts sooner in B is not in this trace: kind
  7 AUD (the first real sample at the DAC after each stream start) is added for the next.
* A's third-loop stutter: from the third loop the game restarts with a full 0xae
  stop/start before the address rewrite (e.g. +68 ms, then the addresses +301 ms) instead
  of the address rewrite alone. Not looked at further yet.

### Trace with AUD (sessions 82-84, 2026-12-20) and the payout baseline

Counter release after the first sample at the DAC (AUD -> REL): ddr4mps A 39.2-39.5 ms
(11 clean starts), ddr4mps **B 19.2-20.0 ms** (20), dm10/gf11 B 39.4-40.7 (97, most
~39.8), dm10/gf11 A 39.9-40.0 (2). The AM-3P freeze is gone (illegalmp3; no 56-frame
hold in session 82).

Cause, in the HPS payout (s573_core_advance_played): after a queue reset the next call
primes the baseline with the raw read pointer; later calls use the pointer lagged by the
256-beat elastic FIFO. ddr4mps writes its setup ~135 ms before 0xae=e000 and B re-arms on
setup writes only, so the reset and the priming happened with the reader parked; the
next poll's lagged pointer was 256 beats behind the baseline (a "negative" step, ignored,
but adopted as the new baseline), and when the drain started the FIFO's 256 beats were
paid as played: frame 1's sync, and so the counter release, ~20 ms early. Where the
reset comes with the enable (A always; dm10/gf11 in B) the priming happens one poll after
the drain starts. Host T35 reproduces it (frame 1 paid at 330 played beats vs 882) and is
RED under S573_MUT_B_NO_REPRIME. Fix: model B re-primes the baseline when the drain turns
on; then all four cases pay at 882 beats. Model A unchanged. Firmware only.

Note for later (A and the Board model): the 882 beats (~40 ms) at which every case now
pays is itself a by-product of the same priming -- frame 1 is 576 beats (26.1 ms); the
other ~10 ms are the two polls before the baseline settles. It is what plays in sync on
illegalmp3's cabinet; it is not modelled on anything.

### Session 85 (2026-12-20, c5c0665): AM-3P in sync; Burning the Floor ~1 s late

illegalmp3: AM-3P now synced in B as in A; the second song (Burning the Floor) had its
arrows far behind the music, notes left after the last beat. Trace: the song's setup
(a0-ec, start 0, end 0x176f85) came at 237953 ms while the preview before it had ENDED
(state E, fpga_ctrl still e000); the game's start (0xae 2000 ... 8000 ... e000) came at
238922 ms, 969 ms later. The HPS mirrors fpga_ctrl as written, so it saw the enables
still set, re-armed on the setup and started decoding and playing at once; at the start
the counter was released 10 ms after STRM+ with the music already ~1 s in.

In bemani the end clears STREAMING_ENABLE in m_mpeg_ctrl itself and nothing is fed while
has_ended; only an enable fall clears it. So: k573dio `hps_ctrl` = the effective ctrl
(B: bit 14 masked by has_ended) goes to CMD_573_MP3CFG instead of the raw fpga_ctrl, and
cfg_epoch steps on its bits 14:13 (A: identical to before). The HPS then stops with the
fabric, re-arms on the next setup without playing, and starts on the game's start.
Bench B14 in tb_k573dio_bemani (RED under MB_MUT_HPS_RAW); host T36 (the HPS side, which
needed no change).

Consequence for previews in B: the address-only restart after an END now plays nothing,
as bemani's code does (before, the HPS played it while the fabric did not stream: the
"plays twice"). The game's full restart ~8.7 s later plays it again. Whether bemani MAME
behaves so is illegalmp3's pending check.

### Session 86 (2026-12-20, 747be5f) and the model A third-loop stutter

Session 86 (ddr4mps, both models, back and forth): counter release after the first sample,
songs B 39.3-39.8 ms (16 starts), A 39.4-39.5 (6); previews B 39.3-39.5 (49), A 39.3-39.5
(8). No start with audio already running; no counter hold before any of 20 ENDs. B previews
now loop: END -> setup (+~220 ms) -> the game's full 0xae re-arm (+133 ms) -> play, 353-359
ms apart (6 loops); illegalmp3 heard no pause and no stutter. Before 747be5f the HPS kept
playing after the END and the game took that for "still playing" and waited ~8.7 s.

Model A's third-loop stutter (session 79): at the end of loop 2 the game sent the 0xae
burst (2000 a000 a000 8000 a000 a000 a000 e000) BEFORE the address rewrite. The HPS's
model-A re-arm rule guessed setup writes from the epoch ("moved by more than one, or with
the enables unchanged") and took the burst for one: it re-armed the ENDED window and played
it from its start while the fabric did not stream; 234 ms later the real setup re-armed it
again and dropped 1.457 s of decoded audio -- the ~1/4 s of preview, then the restart.
MAME's set_fpga_ctrl re-inits nothing. Fix: k573dio counts setup writes for model A too
(cfg_b8[6:0], end writes included; bit 7 stays 0) and the HPS re-arms model A on a value
change or a counted write only (host: the stutter case in the "same window" group, RED under
S573_MUT_A_EPOCH_HEUR; bench: tb_k573dio_bemani A count, RED under MB_MUT_A_NO_SWC). With
that, a model-A start whose setup came early no longer re-arms at the enable either, so the
payout re-prime at the drain start (c5c0665) now applies to both models (T35: all four
cases at 882 beats). The model-A credit rebaseline still follows cfg_epoch (unchanged).

### Session 88 (2026-12-20, 6d100fd): model A previews played once

illegalmp3: in the MAME setting the ddr4mps preview played once and did not loop. Log:
the preview at 0x582788-0x5a0339 started (epoch 32 setup, re-arm; epoch 35 the 0xae burst,
DRAIN ON), the HPS reached its song end at 149.9 s, but the fabric never showed STRM-:
0xae bit 12 stayed up, so the game never restarted it. Cause: s573_mp3_credit rebaselined
model A on cfg_epoch, which also steps on the 0xae burst. Until 6d100fd the HPS re-armed on
that burst too (its first report afterwards was the harmless last+1 marker); since then it
does not, and the rebaseline swallowed the HPS's first real report -- cur ended short of
the end. Fix: k573dio `credit_epoch` = the setup-write count for both models (the HPS's
re-arm points), wired to s573_mp3_credit in emu.sv. Bench tb_s573_mp3_rearm (k573dio +
s573_mp3_credit + the HPS's reports through the preview restart, both models), RED under
MB_MUT_A_CREDIT_CFGEPOCH. This should have been simulated with 6d100fd; it was not, and
the bench now covers it.

### Session 91/92 (2026-12-21, 90c9885)

* ddr4mps previews loop in both models (illegalmp3).
* ddrsbm: previews restart 21-23 ms after the clip's END/STRM- in both models (B
  288864.6 -> 288887.2 ms; A 280540.8 -> 280561.8), the clip ~18.96 s; illegalmp3 hears
  3-4 s of quiet before the repeat -- it is in the clips (decoded below).
  Song-to-song sync differences in ddrsbm (both models): counter start after the first
  sample 39.29-39.62 ms over 6 songs in A; music 2.9-5.9 ms after STRM+. Recorded as a
  README known issue.
* DM10 "Network error (3/--/--)" after a 9-minute OSD pause (session 92, 201.5-760.4 s):
  the Multisession Unit stand-in (s573msu) ran on wall time through the pause and its
  10 s silence rule (GXA25PWB.EBF 0x800009b8) dropped the cabinet; the resumed game's
  frames were ignored ("type ff from unregistered client 1"). Fix: s573_sio1_link word 1
  bit 15 = the core's pause (psx isPaused); the HPS stops the unit's clock while it is
  set (msu_clock_step). Host: test_s573_msu "a 9-minute core pause", RED under
  S573_MUT_MSU_PAUSE_CLOCK; bench tb_s573_sio1_link word1 bit 15 (RED with
  SIO1_MUT_NO_PAUSED).

### ddrsbm preview clips decoded (2026-12-21)

The preview window in session 91 (0x471040-0x4bb2b2, key1 4c6e, ddrsbm descramble) is
303,730 bytes: the disc file D_21.DAT (894jaa02, 303,794 bytes) less a 0x40-byte header
("ST" + two words) -- the game loads the file at 0x471000 and starts the window at +0x40.
tools/s573_clip_decode.c runs a file through support/s573/s573_descramble.c with the
logged key; ffmpeg decodes the result without errors. Each preview file, with the key
from the session-91 CFG lines (D_07 6e43, D_08 3009, D_13 3aaf, D_17 038e, D_20 0aa7 and
one key each for the rest):

| file | clip s | last sound s | silent tail s |
|---|---|---|---|
| D_06 | 19.331 | 15.241 | 4.090 |
| D_07 | 19.513 | 15.578 | 3.935 |
| D_08 | 19.278 | 15.197 | 4.081 |
| D_09 | 18.991 | 15.074 | 3.917 |
| D_10 | 18.991 | 15.072 | 3.919 |
| D_11 | 19.801 | 15.229 | 4.572 |
| D_12 | 19.670 | 15.255 | 4.415 |
| D_13 | 19.409 | 15.466 | 3.943 |
| D_14 | 19.487 | 15.219 | 4.269 |
| D_15 | 18.991 | 15.060 | 3.931 |
| D_16 | 19.984 | 15.201 | 4.783 |
| D_17 | 19.696 | 15.202 | 4.495 |
| D_18 | 18.991 | 15.072 | 3.919 |
| D_19 | 18.991 | 15.074 | 3.917 |
| D_20 | 18.991 | 15.073 | 3.918 |
| D_21 | 18.991 | 15.046 | 3.945 |

"Silent" = every sample within +-1 after the point. Each clip fades out by ~15 s and
then carries 3.9-4.8 s of digital silence, which the game plays through before it
re-arms (restart 21-23 ms after the END in both models). The quiet between loops is
the game's data, not the core.
