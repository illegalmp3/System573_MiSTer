// -----------------------------------------------------------------------------
// k573dio.v - Konami System 573 BEMANI "Digital I/O" board register block
//             (GX894-PWB(B)A, mapped at 0x1f640000)
//
// The Digital I/O board adds, around a XILINX XCS40XL Spartan-XL FPGA (208-pin
// PQFP; NOT an Altera part -- corrected 2026-07-29 against a board photo and
// MAME's own board notes, which give another lot of the same device: "XCS40XL -
// XILINX XCS40XL PQ208AKP9929 A2033251A 4C". The only Altera in this repo is the
// MiSTer Cyclone V we TARGET, under psx/sys/): lamp/light outputs, an
// MP3 streaming path (MAS3507D decoder fed from board DRAM, with a three-word
// descrambler key), the board's own DS2401 serial number, and a small network
// link.
//
// The FPGA has NO configuration PROM: it boots in Xilinx slave-serial mode and the
// GAME uploads a 41,337-byte bitstream at runtime, one bit per write to 0xf8, with
// /PROGRAM, /INIT, DONE and CCLK handled by a separate XILINX XC9536 CPLD behind
// 0xf0-0xff (which is why that range is live with no bitstream loaded). psx-spx
// (expansion-io.md, 2026-10-25) lists six Konami bitstreams (DDR Solo Bass Mix,
// DDR 3rdMIX, Mambo a Go-Go, three Martial Beat files): the DDR and Mambo ones
// implement the same registers and differ in the MP3 descrambling, which is why
// k573_mp3dec.v / support/s573/s573_descramble.c carry two schemes (the default
// and the Solo Bass Mix one); the Martial Beat ones behave differently. (Earlier
// text here said seven; psx-spx b0c10cd moved the GuitarFreaks 2ndMIX file to the
// White I/O board -- it is not a digital I/O bitstream.)
//
// The core does NOT run the uploaded bitstream: the XCS40XL's configuration is
// accepted bit by bit by the CPLD model (k573dio_cpld.v) and the FPGA registers
// below are a re-implementation of what Konami's DDR/Mambo bitstream does.
// Refs: psx-spx arcade/konami/573/expansion-io.md (hardware-tested register map),
// MAME src/mame/konami/k573dio.cpp + k573fpga.cpp (where psx-spx is silent).
//
// What is modelled here and what is not (docs/2026-11-02-source-review.md has the
// list of differences from psx-spx):
//   * register glue, lamps, the board DS2401 (0xee bit 12), the DRAM port, the
//     MAS3507D I2C port (rtl/mas3507d_i2c.v), the CPLD (rtl/k573dio_cpld.v);
//   * the MP3 feeder (rtl/k573_mp3stream.v) advances on the HPS decoder's
//     consumption credit; the MP3 itself is descrambled and decoded on the HPS
//     (support/s573/), not by a MAS3507D model;
//   * the 0xa8 frame counter and 0xca-0xce sample counter follow the HPS decode /
//     PCM drain (MAME's semantics), not the MAS3507D's PI4 / LRCK pins;
//   * the network controller (0x90/0x92, 0xc0-0xc8) is not implemented.
//
// Register map (16-bit, byte offsets within the 0x1f640000 window):
//
//   0x00 r =0x0000  0x02 r =0x0001  0x04/06/0a r =0x0000 (MAME; psx-spx is silent
//            below 0x80)
//   0x80-0x9f, 0xd0-0xdf r =0x1234 (magic, mirrored -- psx-spx)
//   0xa0..a7 w MP3 start/end address hi/lo; r = the written value (MAME; psx-spx:
//            a0/a2 read the live fetch address, a4/a6 read 0xae -- not modelled)
//   0xa8 w key1   r = decoded MP3 frame counter
//   0xaa r  mpeg_status (bit12 DEMAND, 13 IDLE, 14 PLAYING) -- MAME's meanings;
//            psx-spx: 12 PI19, 13 PI8 (error), 14 PI4, 15 WRDY
//   0xac r/w MAS3507D I2C: w bit13=SCL bit12=SDA (open-drain, reset high),
//            r bit13 = SCL host latch (slave never stretches), bit12 =
//            SDA host latch AND slave pull (wired-AND)
//   0xae r/w MP3 feeder control; r bit 12 = streaming
//   0xb0/b2 w  DRAM write address hi/lo     0xb4 r/w DRAM data (auto-increment)
//   0xb6/b8 w  DRAM read  address hi/lo (two pointers, as MAME; psx-spx: one)
//   0xc6/0xc8 r =0x7654 (psx-spx: unimplemented / FIFO reset)
//   0xca/cc r MP3 sample counter (hi/lo latch)  0xcc w reset  0xce r diff
//   0xe0/e2/e4/e6/fa/fc/fe w  lamp outputs (registers 1,0,3,7,4,5,2)
//   0xe0-0xec r = 0x1100 (psx-spx readback; modelled as the 0xee value)
//   0xea w key2   0xec w key3
//   0xee r/w  bit 12 board DS2401 1-wire, bit 8 DS2433 1-wire (unfitted)
//   0xf0-0xfe  XC9536 CPLD (k573dio_cpld.v): 0xf4 w DAC reset (bit 15, 0 =
//            reset), 0xf6 w FPGA /INIT,DONE,/PROGRAM control, 0xf8 w bitstream
//            bit; ALL even offsets 0xf0-0xfe read the 0xf6 status (psx-spx):
//            0xbfff once a bitstream has been clocked in, 0x9fff while the FPGA
//            waits for one (psx-spx readback, 2026-10-25).
//   0x90 w network node id (stored, unused)   0x10 w unknown (MAME)
//
// Each lamp register takes bits [15:12] as a 4-bit value and fans it out to four
// lamp lines with the fixed bit remap {0,2,3,1} (see output() in MAME).
//
// ---- board DRAM backing (parameter BACKING_EXTERNAL) ----
//
// The real board carries 3x HY51V65164A = 24 MiB of sample DRAM; MAME models one
// flat 32 MiB share masked 0x1ffffff, and ddrsbm's POST "MEMORY CHECK" sweeps a
// 16-bit counter pattern over the full 3x 8 MB (22H @0x000000, 22J @0x800000,
// 22G @0x1000000) through the auto-increment port -- one mismatch = BAD.
//
//   BACKING_EXTERNAL=0 (default, iverilog): the RAM_WORDS-word inline array
//     below -- small, aliasing, register-model tests only.
//
//   BACKING_EXTERNAL=1 (Quartus/HW): the 32 MiB window lives in DDR3 behind the
//     mem_rd_*/mem_wr_* channels (s573_ddram_arb in emu.sv; s573_flash SDRAM
//     line-buffer precedent). CPU b4 READS serve from a 2-line (64-bit beat)
//     cache with next-beat prefetch -- the sweep is sequential, so steady-state
//     reads are all hits; a miss stalls the CPU through dio_wait (the patch-0006
//     EXP1 read wait, which HOLDS the read strobe until the line fills -- the
//     auto-increment below is therefore qualified by the hit, firing exactly
//     once, in the completion cycle). CPU b4 WRITES can never stall: they post
//     into a 1024-deep FIFO drained one beat-write at a time (16-bit lane byte
//     enables, no read-modify-write). Overflow is a FAULT: sticky dbg_wfifo_ovf
//     + $fatal in sim -- never silently dropped (no-mask-fault rule).
//     Coherency is drain-before-read: any push invalidates all cached lines
//     (and poisons an in-flight fill), and no read is issued until the FIFO is
//     empty -- so a valid line can never be stale.
//   The MP3 streamer reads through its own single beat-hold line on the same
//   scheduler (lowest priority; its FSM waits on rd_ready).
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module k573dio #(
    parameter integer RAM_WORDS  = 4096,                 // sim-sized DRAM window
    parameter [47:0]  DS_SERIAL  = 48'h0000_0000_0001,   // board DS2401 serial
    parameter integer DS_CLK_HZ  = 1_000_000,
    parameter integer BACKING_EXTERNAL = 0,              // 1 = DDR3-backed 32 MiB
    // Byte offset within the DIO window at or above which a game write would
    // land in the P4b HPS PCM ring (window offset 0x1F10000, 256 KiB).
    //
    // must-fix #2 asked whether the ring collides with the game's own sample RAM.
    // It cannot on real hardware: the GX894 carries 3x HY51V65164A = 24 MiB
    // (22H @0x000000, 22J @0x800000, 22G @0x1000000) and the ring sits at
    // 31.06 MiB -- 7.06 MiB above the last byte the board has memory for. But
    // OUR window is a flat 32 MiB, so a stray write would reach it, and "the game
    // stays inside 24 MiB" is an assumption about SOFTWARE. This flag observes it
    // instead of trusting it; expected to read 0 forever.
    //
    // A RANGE, not a threshold: only the ring itself is harmful, and the rest of
    // the 24-32 MiB space above real DRAM is legitimately exercised -- this bench
    // writes at both 0x1800000 and the very top of the window (0x1FFFFC2), and an
    // ">= base" guard false-fired on the latter.
    parameter [24:0]  RING_GUARD_BASE  = 25'h1F10000,
    parameter [24:0]  RING_GUARD_SIZE  = 25'h0040000   // 256 KiB PCM ring
)(
    input  wire        clk,
    input  wire        rst,

    // bus side (offset within the 0x1f640000 window, as decoded by s573_bus)
    input  wire        sel,
    input  wire [7:0]  off,
    input  wire        we,
    input  wire        re,
    input  wire [15:0] din,
    output reg  [15:0] dout,

    // b4 READ stall (BACKING_EXTERNAL only): high while a b4 read misses the
    // line cache; OR'd into the psx EXP1 read wait (patch 0006) by emu.sv.
    // Never asserts for any other offset, and never for writes.
    output wire        dio_wait,

    // CPLD 0x1f6400f4 bit 15: board audio DAC enable (0 = held in reset/muted).
    // psx-spx: Konami mutes the DAC with it during FPGA and MAS3507D init.
    output reg         dac_en,

    // MP3 descramble scheme select (MAME set_ddrsbm_fpga: 1 = DDR Solo Bass Mix).
    // Was a parameter; now plumbed so P4 can drive it per-game. emu.sv ties it 0
    // until the MP3 path is wired for real.
    input  wire        cfg_ddrsbm,

    // external DIO-RAM backing (BACKING_EXTERNAL=1; both idle otherwise).
    // 4-phase level handshakes into s573_ddram_arb's DIO client (clk_2x side).
    output reg         mem_rd_req,
    output reg  [21:0] mem_rd_addr,    // 64-bit beat index within the 32 MiB window
    input  wire [63:0] mem_rd_q,
    input  wire        mem_rd_ack,
    output reg         mem_wr_req,
    output reg  [23:0] mem_wr_addr,    // 16-bit word index within the window
    output reg  [15:0] mem_wr_data,
    input  wire        mem_wr_ack,

    // sticky posted-write FIFO overflow (a fault, never silent; sim $fatal)
    output wire        dbg_wfifo_ovf,

    // Sticky: the game wrote at/above RING_GUARD_BASE, i.e. into address space
    // the real board has no DRAM for -- and where P4b parks the PCM ring. This
    // is a DETECTOR, not a filter: the write still happens, so a silicon-proven
    // path keeps its exact behaviour. It exists so that if the "24 MiB is all a
    // game can touch" assumption is ever wrong, we find out from a flag instead
    // of from corrupted audio. Expected to read 0 forever.
    output wire        dbg_dio_hi_write,

    // For the HPS log / service (2026-09-28, ddr3mj streams each song into DRAM
    // DURING play). The pushes/drains/reads counters that answered "does the
    // game's data reach DDR3?" (it does: pushes == drains, 24 sectors/s, FIFO
    // never past 1) were retired the same day -- the design sits at 100 % LABs
    // and they cost the fit. What stays is what the service needs:
    output wire [15:0] dbg_wfifo_state, // {ovf sticky, half-full sticky, wf_cnt[10:0], 3'b0}
    output wire [24:0] dbg_ram_adr,     // the DRAM WRITE pointer = how far the game's loader has
                                        // written (the service's loader watermark, s573mp3_core.c)

    // board outputs
    output reg  [31:0] lamp,         // 32 lamp/light lines
    output reg  [15:0] crypto_key1,  // MP3 descrambler keys (to the FPGA path)
    output reg  [15:0] crypto_key2,
    output reg  [15:0] crypto_key3,
    output reg  [31:0] mp3_start,    // MP3 data window in board DRAM
    output reg  [31:0] mp3_end,
    output reg  [15:0] fpga_ctrl,
    output reg  [15:0] network_id,

    // ---- P4b option-(c): what the HPS descrambler needs to see ----
    // The config registers above (mp3_start/end, crypto_key1..3, fpga_ctrl) are
    // the payload; these two are the metadata that makes them usable.
    output reg  [15:0] cfg_epoch,    // ++ per re-arm; HPS re-reads CMD_573_MP3CFG
    // fpga_ctrl as the HPS must see it: model B's has_ended clears bit 14 (bemani
    // k573dio.cpp: m_mpeg_ctrl &= ~STREAMING_ENABLE when the stream ends), so the
    // HPS stops with the fabric and starts again only when the game re-arms the
    // enables -- not on a setup write while ended (illegalmp3 2026-12-20: ddr4mps'
    // second song played ~1 s ahead of its arrows). Model A: fpga_ctrl.
    output wire [15:0] hps_ctrl,
    // s573_mp3_credit's rebaseline trigger: the HPS restarts its consumed-byte
    // count exactly when it re-arms, which is now on a counted setup write in both
    // models (cfg_b8[6:0]). Model A used cfg_epoch, which also steps on enable
    // writes: once the HPS stopped re-arming on ddr4mps' 0xae burst (6d100fd), the
    // rebaseline there swallowed the first real report, cur stopped short of the
    // end, 0xae bit 12 never fell and the preview played once (session 88).
    output wire [15:0] credit_epoch,
    // MAS3507D output gain matrix, decoded off the I2C bus (mas3507d_i2c.v).
    // The game's own output level; zero = mute. Ignoring it is why we clip.
    output wire [19:0] gain_ll,
    output wire [19:0] gain_rr,
    output wire        gain_stb,
    output wire [24:0] mp3_cur_pos,  // streamer position echo (desync check)

    // MP3 sink back-pressure (MAS3507D DEMAND model): high = the downstream sink
    // can accept a byte this cycle. P4b drives this from the HPS byte-FIFO
    // not-full; emu.sv holds it low until then, so the descrambled stream is
    // honestly back-pressured to a halt (the bytes dangle unconsumed anyway)
    // rather than flooding the DIO-RAM read port.
    input  wire        mp3_out_ready,

    // descrambled MP3 byte stream out to the MAS3507D decoder
    output wire [7:0]  mp3_out_byte,
    output wire        mp3_out_valid,

    // ---- MP3 decode COUNTER drivers (P4b HPS minimp3 + PCM-drain transport) ----
    // The gameplay clock the game reads to advance the chart (0xa8 frame count,
    // 0xca/cc sample position) is a DECODE counter -- driven by the HPS decoder,
    // NEVER a bytes-sent proxy (see docs/2026-07-03-p4-mp3-pacing-model.md). These
    // three inputs carry that decode progress into the register block. emu.sv ties
    // them 0 until the HPS decode service exists, so every counter reads a truthful
    // zero (exactly like mas3507d_i2c's frame_count) rather than a fabricated clock.
    input  wire        dec_frame_sync,  // 1-cyc: HPS decoded one MPEG frame (MAME mpeg_frame_sync(1))
    input  wire        dec_frame_idle,  // 1-cyc: an HPS decode produced no frame (MAME mpeg_frame_sync(0))
    input  wire        pcm_sample_tick, // 1-cyc per PCM sample DRAINED @44100Hz -> sample counter++
    // ---- 573 Chart Offset (OSD emu.sv O[106:102]) ----
    // Signed 5-bit MILLISECONDS, -16..+15. Shifts the sample position the GAME reads
    // at 0xca/0xcc/0xce; the internal drain counter is never touched (no-mask
    // doctrine). +N ms reports the counter N*44 samples BEHIND the truthful drain, so
    // the game believes the music is N ms less far along and places arrows N ms
    // LATER; -N ms advances them. This compensates latency OUTSIDE the fabric (the
    // MiSTer audio output path, display) exactly the way the 512-sample elastic
    // buffer lag (docs/2026-09-12-ddr-playable.md) compensates it inside. The tick
    // itself already fires at the buffer's DRAIN, so the fabric is exact to 1 sample.
    input  wire [4:0]  chart_ofs_ms,
    // ---- 573 MP3 Board (OSD O[125], docs/2026-12-15-dio-mp3-bemani-model.md) ----
    // 0 = the MAME model (mainline k573fpga/k573dio, unchanged since 0.270) -- every
    // path below behaves exactly as before; 1 = 987123879113's bemani-branch rewrite
    // ("after hardware testing", 2024). Sampled while rst is high only, so a change
    // takes effect at the next core reset and never mixes the two mid-song.
    input  wire        mp3_model_b,
    // model B (B12): the MP3 output is muted while 0xe8 bit 13 (MAS3507D DAC
    // output) or 0xae bit 13 (MPEG_ENABLE) is clear; always 0 in model A
    output wire        mp3_mute_b,
    // to the HPS (CMD_573_MP3CFG word 8 bits 15:8): {model B, count of 0xa0/a2/
    // a8/ea/ec writes mod 128} -- in model B a re-arm is a start or key write, an
    // end write only moves the end (docs/2026-12-15-dio-mp3-bemani-model.md B7)
    output wire [7:0]  cfg_b8,
    // s573_dio_trace taps (2026-12-17; unused -- and pruned -- without S573_DIO_TRACE)
    output wire [3:0]  trc_state,       // {model B, counter held, streaming, has_ended}
    output wire        trc_fsync,       // HPS frame sync
    output wire [15:0] trc_frames,      // 0xa8 frame counter
    output wire [15:0] trc_cnt,         // sample counter low 16 bits
    output wire        trc_aud          // a real PCM sample went to the DAC
);
    // `make DIO_RAM_STUB=1 k573dio_ram` red/green switch: force the pre-fix
    // aliasing inline array even when the TB asks for the external backing --
    // tb_k573dio_ram is RED under it (the 3x 8 MB regions alias mod 8 KB, the
    // MEMORY CHECK pattern collides) and GREEN by default.
`ifdef DIO_RAM_STUB
    localparam integer EXT_BACKING = 0;
`else
    localparam integer EXT_BACKING = BACKING_EXTERNAL;
`endif

    // ----- MP3 decode counter state (0xa8 / 0xaa / 0xca / 0xcc / 0xce) -----
    // Declared here so the mas3507d_i2c frame-count read can source the real
    // counter; driven by the always block after the MP3 streamer (see there for
    // the full MAME-faithful semantics).
    reg [31:0] mp3_frame_counter;   // decoded MPEG frames (get_mp3_frame_count)
    reg [31:0] mp3_sample_counter;  // PCM sample position (get_counter / 44100)
    reg        mp3_synced;          // counter armed (first frame sync seen since reset)
    reg [31:0] fpga_counter_lat;    // 0xca/cc 32-bit latch (k573dio fpga_counter)
    reg [31:0] mp3_diff_ref;        // 0xce reference (counter at last 0xcc/0xce read)

    // ---- reported sample position = truthful counter shifted by the chart offset ----
    // |ms| * 44 samples (44100/s; 44 is 0.2% low, irrelevant at ms scale). Subtracting
    // SATURATES at 0 (never wraps: a fresh song reports 0 for the first N ms, which is
    // exactly when its audio has not yet reached the speaker). Adding cannot overflow
    // in 32 bits within any song.
    wire        cofs_neg  = chart_ofs_ms[4];
    wire [4:0]  cofs_mag  = cofs_neg ? (~chart_ofs_ms + 5'd1) : chart_ofs_ms;   // 0..16
    wire [10:0] cofs_smp  = {6'd0, cofs_mag} * 11'd44;                          // 0..704
    wire [31:0] mp3_pos_rep = cofs_neg ? (mp3_sample_counter + {21'd0, cofs_smp})
                            : ((mp3_sample_counter >= {21'd0, cofs_smp})
                                ? (mp3_sample_counter - {21'd0, cofs_smp}) : 32'd0);
    reg        mpeg_playing;        // mpeg_status bit14
    reg        mpeg_idle;           // mpeg_status bit13 (model B: MAS CRC ERROR)

    // ---- model B (bemani k573dio.cpp) state. The B counter reuses the A registers:
    // mp3_sample_counter = m_mpeg_sample_counter, fpga_counter_lat =
    // m_mpeg_sample_counter_last, mp3_synced = m_mpeg_sample_counter_enabled,
    // mpeg_idle = PLAYBACK_STATE_CRC_ERROR. Only what A has no register for is new.
    reg        mb;                  // model B selected (latched in reset)
    reg        b_wait_sync;         // m_mpeg_sample_counter_wait_sync
    // The decoder has produced a frame of the current stream. In B the MAS raises
    // CRC ERROR until it can decode a frame of a new stream, which overrides the
    // enable that a 0xcc write gives -- so a 0xcc write made before the stream's
    // first frame leaves the counter waiting for that frame. The HPS decodes ahead
    // (the head's frame sync came before PLAY+), so b_dsync is cleared at a stream
    // start (0xae 13+14 rising), an enable fall and a re-arm, and set by the next
    // frame sync. Without it DDR's 0xcc write 4 us after PLAY+
    // (docs/2026-12-09-board-sync-trace.md) enabled the counter at once, ~39 ms
    // before the MAME model arms it, and the arrows ran early (illegalmp3, ddr4mps,
    // 2026-12-16). Only the 0xcc path is held: a stream start alone keeps the
    // counter running, as in the build GF11/DM10 played well on.
    reg        b_dsync;
    reg [15:0] dev_ctrl;            // 0xe8 m_device_ctrl (bit13 = MAS DAC output/SOI)
    wire       fpga_cfg_done;       // XC9536: the bitstream is in (k573dio_cpld)
    // B: every register below 0xf0 reads 0xffff until the FPGA is configured
    wire       b_unconf  = mb && !fpga_cfg_done;
`ifdef MB_MUT_SBM_HIGH
    wire       b_sbm     = 1'b0;    // mutation: no Solo Bass Mix register differences
`else
    wire       b_sbm     = mb && cfg_ddrsbm;
`endif

    // ----- board DS2401 (1-wire), driven through register 0xee bit 12 -----
    reg         ow_master_low;
    // 0xee bit 8: the DS2433 1-wire bus. psx-spx (expansion-io.md "0x1f6400ee"): the
    // board has an unpopulated DS2433 footprint on its own FPGA pin; write bit 8 = 1
    // pulls that bus low, read bit 8 is its level. Nothing is fitted, so it reads
    // the pull-up (1) unless the host pulls it low.
    reg         ow2_master_low;
    wire        ow_pd;
    wire        ow_line = ~(ow_master_low | ow_pd);  // wired-AND, pulled up
    ds2401 #(.SERIAL(DS_SERIAL), .CLK_FREQ_HZ(DS_CLK_HZ)) board_id (
        .clk(clk), .rst(rst), .dq_in(ow_line), .dq_pd(ow_pd),
        // The DIO board's DS2401 keeps its compile-time SERIAL param (no image load).
        .load_we(1'b0), .load_addr(3'd0), .load_data(8'd0)
    );

    // ----- MAS3507D I2C control port, bit-banged through register 0xac -----
    reg  mas_scl, mas_sda;       // host line latches, reset HIGH (bus idle)
    wire mas_sda_pd;             // slave pull-down (wired-AND onto SDA)
    mas3507d_i2c mas_i2c (
        .clk(clk), .rst(rst),
        .scl(mas_scl), .sda(mas_sda), .sda_pd(mas_sda_pd),
        // the real decoded-frame count (== get_mp3_frame_count); 0 until P4b's HPS
        // decode drives dec_frame_sync -- a truthful zero, not a stub lie.
        .frame_count(mp3_frame_counter),
        .gain_ll(gain_ll), .gain_rr(gain_rr), .gain_stb(gain_stb)
    );

    // ----- DRAM pointers (common to both backings) -----
    reg [24:0] ram_adr;        // write pointer
    assign dbg_ram_adr = ram_adr;
    reg [24:0] ram_read_adr;   // read pointer

    // per-backing b4 data plumbing (assigned inside the generate blocks)
    wire [15:0] b4_rdata;      // read data for a b4 read THIS cycle
    wire        b4_rd_adv;     // this b4 read completes this cycle -> advance ptr
    wire        b4_wr_adv = sel && we && (off == 8'hb4);   // writes never stall

    // ----- MP3 streaming: read DRAM, descramble, emit bytes to the MAS3507D -----
    // The DRAM read port is a req/ready handshake (registered data, held until
    // the next request) so an external backing can insert real latency.
    wire [24:0] s_rd_addr;
    wire        s_rd_req;
    wire [15:0] s_rd_data;
    wire        s_rd_ready;
    wire [15:0] fpga_ctrl_rb;

    // MP3 stream re-arm (MAME update_mp3_decode_state): any write to the MP3 setup
    // registers -- start hi/lo (a0/a2), end hi/lo (a4/a6), key1/2/3 (a8/ea/ec) --
    // re-inits the stream (cur<-start, re-seed keys). One-cycle pulse (bus write is
    // one cycle). Fixes the pre-fix one-shot that ignored an mp3_end extension.
    wire mp3_reload_a = sel && we &&
        (off == 8'ha0 || off == 8'ha2 || off == 8'ha4 || off == 8'ha6 ||
         off == 8'ha8 || off == 8'hea || off == 8'hec);
    // Model B: an end write (a4/a6) only moves the end -- the stream carries on
    // from the live address (bemani mpeg_end_adr_*_w). A start write sets the live
    // address and a key write the live keys; the re-init covers both (the fabric's
    // key schedule feeds nothing: the HPS descrambles, s573_mp3_credit paces cur).
    wire end_wr    = sel && we && (off == 8'ha4 || off == 8'ha6);
`ifdef MB_MUT_END_REARM
    wire mp3_reload = mp3_reload_a;
`else
    wire mp3_reload = mp3_reload_a && !(mb && end_wr);
`endif
    reg  end_wr_q = 1'b0;
    always @(posedge clk) end_wr_q <= rst ? 1'b0 : (mb && end_wr);
    // The re-arm writes, counted for the HPS (CMD_573_MP3CFG word 8 [14:8]): it must
    // see a rewrite of identical values, which no value compare can. Model B: start
    // and key writes (an end write only moves the end). Model A: every setup write,
    // the end included -- each is a re-init in MAME (update_mp3_decode_state);
    // enable writes are not (set_fpga_ctrl). Model A used to send 0 here and the HPS
    // guessed from the epoch, which mistook ddr4mps' preview stop/start burst for a
    // setup (the third-loop stutter, 2026-12-20). Bit 7 = model B.
    reg [6:0] setup_wr_cnt = 7'd0;
`ifdef MB_MUT_A_NO_SWC
    wire swc_inc = mb && mp3_reload_a && !end_wr;
`else
    wire swc_inc = mp3_reload_a && (!mb || !end_wr);
`endif
    always @(posedge clk)
        if (rst) setup_wr_cnt <= 7'd0;
        else if (swc_inc) setup_wr_cnt <= setup_wr_cnt + 7'd1;
    assign cfg_b8 = {mb, setup_wr_cnt};
`ifdef MB_MUT_A_CREDIT_CFGEPOCH
    assign credit_epoch = mb ? {9'd0, setup_wr_cnt} : cfg_epoch;     // 6d100fd
`else
    assign credit_epoch = {9'd0, setup_wr_cnt};
`endif

    // ---- model B end of stream (B8/B10) ----
    // "Once the last word of the stream has gone out, the FPGA drops streaming
    // enable itself" (bemani mpeg_data_transfer): has_ended, and bit 14 reads 0 in
    // the effective control register that the streamer, the 0xae status and B's
    // enable-edge rules see. fpga_ctrl itself stays as the GAME wrote it -- the HPS
    // drives its drain from that, and the MAS3507D keeps playing what it holds.
    // has_ended is cleared when a 0xae write takes bit 13 or 14 from 1 to 0.
    reg        b_ended = 1'b0;
    wire       s_busy;
    wire [15:0] eff_ctrl = mb ? (fpga_ctrl & ~{1'b0, b_ended, 14'd0}) : fpga_ctrl;
    wire       ae_wr     = sel && we && (off == 8'hae);
    wire       b_fall    = ae_wr && ((~din[14] & eff_ctrl[14]) | (~din[13] & eff_ctrl[13]));

    // ... but the STREAMER's copy of the pulse must arrive ONE CYCLE LATE. mp3_reload
    // is combinational on the bus write, while the register that write updates lands
    // non-blocking on the SAME posedge -- and k573_mp3stream does `cur <= mp3_start`
    // on that same edge, so it would sample the PRE-write mp3_start and re-arm to the
    // previous song's address. MAME cannot have this: k573dio.cpp stores the register
    // FIRST and only then calls update_mp3_decode_state(). Delaying by one cycle makes
    // the streamer sample post-write values, which is the same ordering.
    // Self-healed by any FURTHER setup write (each one re-pulses), so it only bit when
    // a0/a2 closed the burst -- see sim/tb_dio_mp3_reload.v.
    // The pulse COUNT is preserved (one per write, even back-to-back), so the mp3_end
    // extension re-arm is unaffected. The decode-counter resets below deliberately stay
    // on the undelayed pulse: they only zero counters, sample no register value, and a
    // counter cannot advance in the one cycle of skew.
`ifdef MP3_RELOAD_RACE
    wire mp3_reload_s = mp3_reload;      // pre-fix: same-edge pulse -> stale mp3_start
`else
    reg  mp3_reload_q = 1'b0;
    always @(posedge clk) mp3_reload_q <= rst ? 1'b0 : mp3_reload;
    wire mp3_reload_s = mp3_reload_q;
`endif

    k573_mp3stream u_stream (
        .clk(clk), .rst(rst),
        .fpga_ctrl(eff_ctrl), .ddrsbm(cfg_ddrsbm), .model_b(mb),
        .mp3_start(mp3_start[24:0]), .mp3_end(mp3_end[24:0]),
        .key1(crypto_key1), .key2(crypto_key2), .key3(crypto_key3),
        .reload(mp3_reload_s),
        .rd_addr(s_rd_addr), .rd_req(s_rd_req),
        .rd_data(s_rd_data), .rd_ready(s_rd_ready),
        .out_ready(mp3_out_ready),
        .out_byte(mp3_out_byte), .out_valid(mp3_out_valid),
        .byte_counter(), .fpga_ctrl_rb(fpga_ctrl_rb), .busy(s_busy),
        .cur_pos(mp3_cur_pos)
    );

    // ---- P4b option-(c) config epoch --------------------------------------
    // Bumped on the SAME (registered) pulse that re-arms the streamer, so the
    // epoch can never advertise a config the streamer has not adopted yet.
    // The HPS watches this one word every poll and re-reads CMD_573_MP3CFG only
    // when it moves; a monotonic COUNTER, never a sticky bit, because two song
    // changes between polls must not look like one (transport-design must-fix
    // #1). Free-running wrap at 2^16 is fine: the HPS compares for INEQUALITY,
    // it never orders epochs.
    // INVARIANT: cfg_epoch moves whenever ANYTHING the HPS mirrors changes -- not
    // just on a song re-arm. Three sources, and the last two are easy to miss:
    //
    //  * mp3_reload_s   -- new song (start/end/keys rewritten).
    //  * cfg_ddrsbm     -- an OSD bit (emu.sv O[101]); moves with NO game activity
    //                      at all. Miss it and the HPS keeps the previous key
    //                      schedule: noise, with every decode counter still GREEN.
    //  * fpga_ctrl[14:13] -- MP3_ENABLE / STREAMING_ENABLE, i.e. the game pressing
    //                      play or stop. MAME's set_fpga_ctrl deliberately does NOT
    //                      re-arm the stream (k573_mp3stream's header), so these
    //                      bits move with no reload pulse. The HPS drives the PCM
    //                      drain from them, so without this it would never learn
    //                      that playback started and the drain would stay off --
    //                      silence, with nothing anywhere reporting an error.
    //  * model B: has_ended rising/falling moves hps_ctrl[14] -- the same rule.
`ifdef MB_MUT_HPS_RAW
    assign hps_ctrl = fpga_ctrl;
`else
    assign hps_ctrl = eff_ctrl;
`endif
    reg       cfg_ddrsbm_q = 1'b0;
    reg [1:0] fpga_en_q    = 2'b00;
    always @(posedge clk) begin
        if (rst) begin
            cfg_epoch     <= 16'd0;
            cfg_ddrsbm_q  <= cfg_ddrsbm;
            fpga_en_q     <= hps_ctrl[14:13];
        end else begin
            cfg_ddrsbm_q <= cfg_ddrsbm;
            fpga_en_q    <= hps_ctrl[14:13];
            if (mp3_reload_s || end_wr_q || (cfg_ddrsbm != cfg_ddrsbm_q)
                             || (hps_ctrl[14:13] != fpga_en_q))
                cfg_epoch <= cfg_epoch + 16'd1;
        end
    end

    // =========================================================================
    // MP3 decode counters + mpeg_status (0xa8 / 0xaa / 0xca / 0xcc / 0xce)
    //
    // Faithful to MAME 0.285 k573fpga.cpp / k573dio.cpp. These are the registers
    // the game polls to advance the chart clock; the ddrsbm stage-"ready" loop
    // waits on the sample counter. Driven by the HPS decode / PCM-drain inputs
    // (dec_frame_sync / dec_frame_idle / pcm_sample_tick), all idle until P4b.
    //
    //  * 0xa8 get_mp3_frame_count = mp3_frame_counter & 0xffff. Increments once per
    //    decoded MPEG frame while FPGA_FRAME_COUNTER_ENABLE (fpga_ctrl bit15) is
    //    set; clearing bit15 resets it (MAME set_fpga_ctrl); a decode-state change
    //    (mp3_reload) also resets it (update_mp3_decode_state).
    //  * 0xcc mp3_counter_low_r = get_counter() & 0xffff, get_counter =
    //    counter_value*44100 = the PCM SAMPLE POSITION (elapsed 44100Hz samples
    //    since the first frame sync). Reading 0xcc LATCHES the full 32-bit counter;
    //    0xca returns that latch's high word -- the game reads 0xcc then 0xca and
    //    gets a coherent 32-bit value. reset_counter (0xcc write, or mp3_reload)
    //    zeroes + disarms it; the first frame sync re-arms + zeroes it.
    //    DRIVEN OFF PCM DRAIN (pcm_sample_tick), never bytes-sent: bytes != samples
    //    under VBR, so a bytes proxy would drift the arrow sync (the P4 plan's
    //    single biggest correctness risk).
    //  * 0xaa get_mpeg_ctrl = mpeg_status: bit12 DEMAND (= sink back-pressure
    //    mp3_out_ready), bit13 IDLE, bit14 PLAYING (toggled by the frame-sync
    //    pulses), bit15 ENABLED (defined but never set in MAME 0.285 -> 0).
    //  * 0xce mp3_counter_diff_r = samples since the last counter read. MAME notes
    //    it has no active game usages; modeled as a best-effort delta.
    //
    // NOTE (ddrsbm): MAME's ddrsbm counter free-runs on wall-clock even when no
    // audio plays; we source it from real PCM drain per the P4 plan (no-mask: never
    // invent a clock the decoder did not produce). For continuous playback the two
    // match; the audio-stopped divergence is a P4c silicon-verify item.
    // =========================================================================
    reg        re_prev;
    reg  [7:0] off_prev;
    wire rd_active = sel && re;
    wire rd_end    = re_prev && !rd_active;            // a register read just ended
    wire rd_cc     = rd_active && (off == 8'hcc);      // get_counter: latch on read
    wire cc_end    = rd_end && (off_prev == 8'hcc);    // advance the 0xce diff ref
    wire ce_end    = rd_end && (off_prev == 8'hce);
    wire cnt_rst_w = sel && we && (off == 8'hcc);      // mp3_counter_low_w -> reset_counter
    // FPGA_FRAME_COUNTER_ENABLE (fpga_ctrl bit15) 1->0 resets the frame counter
    // (MAME set_fpga_ctrl checks the new data vs the old fpga_status).
    wire fce_clr   = sel && we && (off == 8'hae) && ~din[15] && fpga_ctrl[15];

    // 0xaa: {ENABLED=0, PLAYING, IDLE, DEMAND, 12'b0}
    //  model B: {ENABLED=1 (always), PLAYING, CRC_ERROR, DEMAND, 12'b0}
    wire [15:0] mpeg_status = {mb, mpeg_playing, mpeg_idle, mp3_out_ready, 12'b0};

    // has_ended: set when the enabled stream has reached its end with no word in
    // flight (an empty window ends at once, as in bemani); cleared by a falling
    // enable write, a reset or a reconfiguration.
    always @(posedge clk) begin
        if (rst || !mb || !fpga_cfg_done)
            b_ended <= 1'b0;
        else if (b_fall)
            b_ended <= 1'b0;
`ifndef MB_MUT_NO_END_CLEAR
        else if (eff_ctrl[14] && !s_busy && (mp3_cur_pos >= mp3_end[24:0]))
            b_ended <= 1'b1;
`endif
    end

    assign trc_state  = {mb, ~mp3_synced, fpga_ctrl_rb[12], b_ended};
    assign trc_fsync  = dec_frame_sync;
    assign trc_frames = mp3_frame_counter[15:0];
    assign trc_cnt    = mp3_sample_counter[15:0];
    assign trc_aud    = pcm_sample_tick;

`ifdef MB_MUT_NO_MUTE
    assign mp3_mute_b = 1'b0;
`else
    assign mp3_mute_b = mb && !(dev_ctrl[13] && fpga_ctrl[13]);
`endif

    // ---- model B register events (bemani k573dio.cpp) ----
    wire ca_end    = rd_end && (off_prev == 8'hca);
    // mpeg_ctrl_w: "Both of these flags need to be enabled to start the sample
    // counter again after it is cleared. Note: Does not reset the counter on ddrsbm"
`ifdef MB_MUT_NO_AE_RESET
    wire b_ae_start = 1'b0;
`else
    wire b_ae_start = mb && !b_sbm && sel && we && (off == 8'hae) && din[13] && din[14]
                      && !(eff_ctrl[13] && eff_ctrl[14]);
`endif
    // SOI counting stops with the MAS3507D's DAC output (0xe8 bit 13: "SOI counting
    // disabled, CLKO disabled so I2S output to DAC stops working too")
`ifdef MB_MUT_NO_SOI_GATE
    wire b_soi = pcm_sample_tick;
`else
    wire b_soi = pcm_sample_tick && dev_ctrl[13];
`endif
    // reset_fpga_state(): the B registers sit at their reset values until the FPGA
    // is configured (and again from the moment a reconfiguration starts)
    wire b_hold = mb && !fpga_cfg_done;

    always @(posedge clk) begin
        if (rst || b_hold) begin
            mp3_frame_counter  <= 32'd0;
            mp3_sample_counter <= 32'd0;
            // A: disarmed until the first frame sync; B: m_mpeg_sample_counter_enabled
            // = true and wait_sync = true at reset_fpga_state()
            mp3_synced         <= rst ? mp3_model_b : 1'b1;
            b_wait_sync        <= 1'b1;
            b_dsync            <= 1'b0;
            fpga_counter_lat   <= 32'd0;
            mp3_diff_ref       <= 32'd0;
            mpeg_playing       <= 1'b0;
            // A: IDLE = 0; B: m_mpeg_status = 1 << PLAYBACK_STATE_CRC_ERROR
            mpeg_idle          <= rst ? mp3_model_b : 1'b1;
            re_prev            <= 1'b0;
            off_prev           <= 8'd0;
            if (rst) mb        <= mp3_model_b;
        end else if (!mb) begin
            // ================= model A (MAME 0.285-0.289), unchanged ==============
            re_prev  <= rd_active;
            off_prev <= off;

            // ---- 0xa8 decoded-frame counter ----
            if (mp3_reload || fce_clr)
                mp3_frame_counter <= 32'd0;
            else if (dec_frame_sync && fpga_ctrl[15])
                mp3_frame_counter <= mp3_frame_counter + 32'd1;

            // ---- sample counter (get_counter = PCM sample position, 44100/s) ----
            if (mp3_reload || cnt_rst_w) begin
                mp3_sample_counter <= 32'd0;
                mp3_synced         <= 1'b0;             // disarm until the next frame sync
            end else if (dec_frame_sync && !mp3_synced) begin
                mp3_sample_counter <= 32'd0;            // first sync since reset: t=0
                mp3_synced         <= 1'b1;
            end else if (mp3_synced && pcm_sample_tick) begin
                mp3_sample_counter <= mp3_sample_counter + 32'd1;
            end

            // ---- 0xca/cc latch: reading 0xcc captures the full 32-bit counter.
            // The registered latch here and the live low word returned by the read
            // mux both sample mp3_sample_counter on the same posedge, and the EXP1
            // slave captures dout after re drops -- so the 0xcc low word and the
            // later 0xca high word are coherent to the same instant.
            if (rd_cc) fpga_counter_lat <= mp3_pos_rep;          // the GAME-visible position

            // ---- 0xce diff reference: reset re-references it to "now" (MAME
            // reset_counter sets counter_current=now -> 0xce reads ~0), else advance
            // after a 0xcc / 0xce read completes. Reset takes precedence.
            if (mp3_reload || cnt_rst_w) mp3_diff_ref <= 32'd0;
            else if (cc_end || ce_end)   mp3_diff_ref <= mp3_pos_rep;

            // ---- mpeg_status PLAYING / IDLE (MAME mpeg_frame_sync 1 / 0) ----
            if (dec_frame_sync)      begin mpeg_playing <= 1'b1; mpeg_idle <= 1'b0; end
            else if (dec_frame_idle) begin mpeg_playing <= 1'b0; mpeg_idle <= 1'b1; end
        end else begin
            // ================= model B (bemani k573dio.cpp) =======================
            // MAS events. A failed fill_buffer() is frame_sync(0) + crc_error(1); a
            // decoded frame is crc_error(0) + frame_sync(1). The core's HPS reports
            // the first as dec_frame_idle and the second as dec_frame_sync
            // (docs/2026-12-15-dio-mp3-bemani-model.md, "Mapping onto the core").
            re_prev  <= rd_active;
            off_prev <= off;

            // ---- 0xa8 frame counter: only 0xae bit 15 1->0 clears it (setup
            // writes no longer do -- B has no update_mp3_decode_state) ----
`ifdef MB_MUT_FRAME_RELOAD
            if (mp3_reload || fce_clr)
`else
            if (fce_clr)
`endif
                mp3_frame_counter <= 32'd0;
            else if (dec_frame_sync && fpga_ctrl[15])
                mp3_frame_counter <= mp3_frame_counter + 32'd1;

            // ---- PLAYING / CRC_ERROR ----
            if (dec_frame_sync)      begin mpeg_playing <= 1'b1; mpeg_idle <= 1'b0; end
            else if (dec_frame_idle) begin mpeg_playing <= 1'b0; mpeg_idle <= 1'b1; end

            // ---- sample counter, last, enabled, wait_sync ----
            if (cnt_rst_w) begin
                // mpeg_sample_counter_low_w: any value resets it; not sbm: enabled =
                // the stream status (mpeg_ctrl_r bit 12); sbm keeps it running
                mp3_sample_counter <= 32'd0;
                fpga_counter_lat   <= 32'd0;
`ifdef MB_MUT_CC_NO_DSYNC
                if (!b_sbm) mp3_synced <= fpga_ctrl_rb[12];
`else
                if (!b_sbm) mp3_synced <= fpga_ctrl_rb[12] && b_dsync;
`endif
            end else if (b_ae_start) begin
                mp3_sample_counter <= 32'd0;
                fpga_counter_lat   <= 32'd0;
            end else if (ce_end) begin
                // mpeg_sample_counter_diff_r: "clear out the bottom 16-bits of the
                // sample counter register for further calculations"
                mp3_sample_counter[15:0] <= 16'd0;
                fpga_counter_lat[15:0]   <= 16'd0;
            end else begin
                if (cc_end || (ca_end && !b_sbm))
                    fpga_counter_lat <= mp3_sample_counter;
                if (b_soi && mp3_synced)
                    mp3_sample_counter <= mp3_sample_counter + 32'd1;
            end

            if (dec_frame_sync)                          b_dsync <= 1'b1;
            if (b_ae_start || b_fall || mp3_reload)      b_dsync <= 1'b0;

            if (!cnt_rst_w) begin
                if (dec_frame_idle) begin
                    // crc_error(1): wait for the next recognised frame
                    b_wait_sync <= 1'b1;
                    mp3_synced  <= 1'b0;
                end else if (dec_frame_sync) begin
                    // crc_error(0) clears wait_sync; frame_sync(1) with 0xae bit 15
                    // set re-enables: (wait_sync || (!enabled && !wait_sync))
                    // evaluated after crc_error(0) is (!enabled)
                    b_wait_sync <= 1'b0;
`ifdef MB_MUT_SYNC_ANY
                    if (!mp3_synced) mp3_synced <= 1'b1;
`else
                    if (fpga_ctrl[15] && !mp3_synced) mp3_synced <= 1'b1;
`endif
                end
            end
        end
    end

    // =========================================================================
    // backing: inline sim array (default) or DDR3 line cache + posted-write FIFO
    // =========================================================================
    generate if (EXT_BACKING == 0) begin : g_int

        reg [15:0] ram [0:RAM_WORDS-1];
        wire [24:0] widx = (ram_adr      >> 1) & (RAM_WORDS-1);
        wire [24:0] ridx = (ram_read_adr >> 1) & (RAM_WORDS-1);

        always @(posedge clk)
            if (b4_wr_adv) ram[widx] <= din;

        assign b4_rdata  = ram[ridx];
        assign b4_rd_adv = sel && re && (off == 8'hb4);
        assign dio_wait  = 1'b0;
        assign dbg_wfifo_ovf = 1'b0;
        assign dbg_dio_hi_write = 1'b0;
        assign dbg_wfifo_state = 16'd0;

        // MP3 read port: registered one-cycle serve
        reg [15:0] s_dat_r;
        reg        s_rdy_r;
        always @(posedge clk) begin
            if (rst) begin
                s_rdy_r <= 1'b0;
            end else begin
                s_rdy_r <= 1'b0;
                if (s_rd_req && !s_rdy_r) begin
                    s_dat_r <= ram[(s_rd_addr >> 1) & (RAM_WORDS-1)];
                    s_rdy_r <= 1'b1;
                end
            end
        end
        assign s_rd_data  = s_dat_r;
        assign s_rd_ready = s_rdy_r;

        // external channels idle
        always @(*) begin
            mem_rd_req  = 1'b0; mem_rd_addr = 22'd0;
            mem_wr_req  = 1'b0; mem_wr_addr = 24'd0; mem_wr_data = 16'd0;
        end

    end else begin : g_ext

        // ---- 2-line beat cache (CPU) + 1-line (MP3) ----
        reg         lineA_v, lineB_v, lineM_v;
        reg [21:0]  lineA_t, lineB_t, lineM_t;
        reg [63:0]  lineA_d, lineB_d, lineM_d;
        reg [21:0]  last_beat;         // most recently served CPU beat
        reg         last_v;            // ... valid -> prefetch last_beat+1

        // ---- posted-write FIFO (1024 x {word index, data}) ----
        reg [39:0]  wfifo [0:1023];
        reg [9:0]   wf_wp, wf_rp;
        reg [10:0]  wf_cnt;
        reg         ovf;

        // ---- scheduler ----
        localparam [2:0] E_IDLE   = 3'd0,
                         E_WR     = 3'd1,  // write req held until ack
                         E_WR_END = 3'd2,  // wait ack low
                         E_RD     = 3'd3,  // read req held until ack
                         E_RD_END = 3'd4;  // wait ack low
        localparam [1:0] W_CPU = 2'd0, W_PF = 2'd1, W_MP3 = 2'd2;
        reg [2:0]  est;
        reg [1:0]  rd_who;
        reg        poison;             // a push landed while a fill was in flight

        // posted-write push ACCEPT (shared by the push branch and the pop's
        // same-cycle compensation): a full-FIFO push is DROPPED, so the pop
        // must not re-add it -- else wf_cnt runs one ahead of true occupancy
        // forever and every later drain pops a lap-stale slot.
        wire        push_ok  = (sel && we && (off == 8'hb4)) && (wf_cnt != 11'd1024);

        // ---- CPU b4 read serve (combinational) ----
        wire        b4r      = sel && re && (off == 8'hb4);
        wire [21:0] cpu_beat = ram_read_adr[24:3];
        wire        hitA     = lineA_v && (lineA_t == cpu_beat);
        wire        hitB     = lineB_v && (lineB_t == cpu_beat);
        wire [63:0] cpu_line = hitA ? lineA_d : lineB_d;
        wire [63:0] cpu_shft = cpu_line >> {ram_read_adr[2:1], 4'b0000};
        wire        cpu_ok   = hitA | hitB;

        assign b4_rdata  = cpu_shft[15:0];
        assign b4_rd_adv = b4r && cpu_ok;   // completion cycle only (see header)
        assign dio_wait  = b4r && !cpu_ok;
        assign dbg_wfifo_ovf = ovf;
        reg hiwr = 1'b0;
        assign dbg_dio_hi_write = hiwr;
        // {ovf (sticky), reached >= 512 (sticky), current occupancy[10:0], 3'b0}
        reg wf_half = 1'b0;
        assign dbg_wfifo_state = {ovf, wf_half, wf_cnt, 3'b000};
        always @(posedge clk) begin
            if (rst) wf_half <= 1'b0;
            else if (wf_cnt >= 11'd512) wf_half <= 1'b1;
        end

        // ---- MP3 serve: own line, registered pulse ----
        wire [21:0] mp3_beat = s_rd_addr[24:3];
        wire        hitM     = lineM_v && (lineM_t == mp3_beat);
        wire [63:0] mp3_shft = lineM_d >> {s_rd_addr[2:1], 4'b0000};
        reg  [15:0] s_dat_r;
        reg         s_rdy_r;
        assign s_rd_data  = s_dat_r;
        assign s_rd_ready = s_rdy_r;

        // prefetch target: the beat after the last served one, if absent
        wire [21:0] pf_beat = last_beat + 22'd1;
        wire        pf_cached = (lineA_v && (lineA_t == pf_beat)) ||
                                (lineB_v && (lineB_t == pf_beat));
        // fill placement: keep the line holding the in-use (last served) beat
        wire        fill_into_B = lineA_v && (lineA_t == last_beat);

        always @(posedge clk) begin
            if (rst) begin
                lineA_v <= 1'b0; lineB_v <= 1'b0; lineM_v <= 1'b0;
                lineA_t <= 22'd0; lineB_t <= 22'd0; lineM_t <= 22'd0;
                lineA_d <= 64'd0; lineB_d <= 64'd0; lineM_d <= 64'd0;
                last_beat <= 22'd0; last_v <= 1'b0;
                wf_wp <= 10'd0; wf_rp <= 10'd0; wf_cnt <= 11'd0; ovf <= 1'b0;
                est <= E_IDLE; rd_who <= W_CPU; poison <= 1'b0;
                // only the REQUESTS are reset. The address/data registers hold:
                // s573_ddram_arb finishes an op that is on the bus when a reset
                // cuts the handshake (Avalon: a command stays until accepted),
                // and zeroing them here would turn an in-flight write into
                // "write 0 to word 0" (2026-12-07, tb_s573_ddram_arb_reset)
                mem_rd_req <= 1'b0;
                mem_wr_req <= 1'b0;
                s_rdy_r <= 1'b0; s_dat_r <= 16'd0;
            end else begin
                s_rdy_r <= 1'b0;

                // -- CPU serve bookkeeping --
                if (b4_rd_adv) begin
                    last_beat <= cpu_beat;
                    last_v    <= 1'b1;
                end

                // -- MP3 serve (from its own line) --
                if (s_rd_req && hitM && !s_rdy_r) begin
                    s_dat_r <= mp3_shft[15:0];
                    s_rdy_r <= 1'b1;
                end

                // -- posted write: push (never stalls) --
                if (b4_wr_adv) begin
                    if (wf_cnt == 11'd1024) begin
                        ovf <= 1'b1;   // fail LOUD, never silent
                        // synthesis translate_off
                        $fatal(1, "k573dio: posted-write FIFO overflow");
                        // synthesis translate_on
                    end else begin
                        if (ram_adr[24:1] >= RING_GUARD_BASE[24:1] &&
                            ram_adr[24:1] <  (RING_GUARD_BASE[24:1] + RING_GUARD_SIZE[24:1]))
                            hiwr <= 1'b1;
                        wfifo[wf_wp] <= {ram_adr[24:1], din};
                        wf_wp  <= wf_wp + 10'd1;
                        wf_cnt <= wf_cnt + 11'd1;
                    end
                    // coherency: writes invalidate every cached line; an
                    // in-flight fill is poisoned (its data may predate this write)
                    lineA_v <= 1'b0; lineB_v <= 1'b0; lineM_v <= 1'b0;
                    last_v  <= 1'b0;
                    if (est == E_RD || est == E_RD_END) poison <= 1'b1;
                end

                // -- scheduler --
                case (est)
                    E_IDLE: begin
                        poison <= 1'b0;
                        if (wf_cnt != 11'd0) begin
                            // drain-before-read keeps the lines coherent
                            {mem_wr_addr, mem_wr_data} <= wfifo[wf_rp];
                            wf_rp  <= wf_rp + 10'd1;
                            // a same-cycle ACCEPTED push already added its +1;
                            // a dropped (overflow) push must not be re-added
                            wf_cnt <= wf_cnt - 11'd1 + (push_ok ? 11'd1 : 11'd0);
                            est    <= E_WR;
                        end else if (b4r && !cpu_ok && !b4_wr_adv) begin
                            mem_rd_addr <= cpu_beat;
                            rd_who      <= W_CPU;
                            est         <= E_RD;
                        end else if (s_rd_req && !hitM && !b4_wr_adv) begin
                            mem_rd_addr <= mp3_beat;
                            rd_who      <= W_MP3;
                            est         <= E_RD;
                        end else if (last_v && !pf_cached && !b4_wr_adv) begin
                            mem_rd_addr <= pf_beat;
                            rd_who      <= W_PF;
                            est         <= E_RD;
                        end
                    end
                    E_WR: begin
                        mem_wr_req <= 1'b1;
                        if (mem_wr_req && mem_wr_ack) begin
                            mem_wr_req <= 1'b0;
                            est        <= E_WR_END;
                        end
                    end
                    E_WR_END: if (!mem_wr_ack) est <= E_IDLE;
                    E_RD: begin
                        mem_rd_req <= 1'b1;
                        if (mem_rd_req && mem_rd_ack) begin
                            mem_rd_req <= 1'b0;
                            // validate the fill unless a write poisoned it
                            // (b4_wr_adv covers a push in this very cycle)
                            if (!poison && !b4_wr_adv) begin
                                if (rd_who == W_MP3) begin
                                    lineM_d <= mem_rd_q;
                                    lineM_t <= mem_rd_addr;
                                    lineM_v <= 1'b1;
                                end else if (fill_into_B) begin
                                    lineB_d <= mem_rd_q;
                                    lineB_t <= mem_rd_addr;
                                    lineB_v <= 1'b1;
                                end else begin
                                    lineA_d <= mem_rd_q;
                                    lineA_t <= mem_rd_addr;
                                    lineA_v <= 1'b1;
                                end
                            end
                            est <= E_RD_END;
                        end
                    end
                    E_RD_END: if (!mem_rd_ack) est <= E_IDLE;
                    default: est <= E_IDLE;
                endcase
            end
        end

    end endgenerate

    // fan a lamp register's high nibble out to four lamp lines (remap {0,2,3,1})
    task set_lamp(input [2:0] offs, input [15:0] d);
        begin
            lamp[{offs,2'd0}]        <= d[12];          // 4*offs + 0  <- bit 0
            lamp[{offs,2'd0} + 3'd1] <= d[14];          // 4*offs + 1  <- bit 2
            lamp[{offs,2'd0} + 3'd2] <= d[15];          // 4*offs + 2  <- bit 3
            lamp[{offs,2'd0} + 3'd3] <= d[13];          // 4*offs + 3  <- bit 1
        end
    endtask

    always @(posedge clk) begin
        if (rst) begin
            lamp <= 32'd0; crypto_key1 <= 16'd0; crypto_key2 <= 16'd0;
            crypto_key3 <= 16'd0; mp3_start <= 32'd0; mp3_end <= 32'd0;
            fpga_ctrl <= 16'd0; network_id <= 16'd0;
            ram_adr <= 25'd0; ram_read_adr <= 25'd0; ow_master_low <= 1'b0;
            ow2_master_low <= 1'b0;
            mas_scl <= 1'b1; mas_sda <= 1'b1;
            dac_en <= 1'b1;
            dev_ctrl <= 16'd0;
        end else begin
            if (sel && we) begin
                case (off)
                    8'h90: network_id      <= din;
                    8'ha0: mp3_start[31:16] <= din;
                    8'ha2: mp3_start[15:0]  <= din;
                    8'ha4: mp3_end[31:16]   <= din;
                    8'ha6: mp3_end[15:0]    <= din;
                    8'ha8: crypto_key1      <= din;
`ifndef DIO_I2C_STUB
                    8'hac: begin mas_scl <= din[13]; mas_sda <= din[12]; end
`endif
                    8'hae: fpga_ctrl        <= din;
                    8'hb0: ram_adr          <= {din[8:0], ram_adr[15:0]};
                    8'hb2: ram_adr          <= {ram_adr[24:16], din};
                    8'hb6: ram_read_adr     <= {din[8:0], ram_read_adr[15:0]};
                    8'hb8: ram_read_adr     <= {ram_read_adr[24:16], din};
                    8'he0: set_lamp(3'd1, din);
                    8'he2: set_lamp(3'd0, din);
                    8'he4: set_lamp(3'd3, din);
                    8'he6: set_lamp(3'd7, din);
                    8'he8: dev_ctrl         <= din;   // model B only (MAS DAC/SOI, RAM)
                    8'hea: crypto_key2      <= din;
                    8'hec: crypto_key3      <= din;
                    8'hee: begin ow_master_low <= din[12]; ow2_master_low <= din[8]; end
                    8'hfa: set_lamp(3'd4, din);
                    8'hfc: set_lamp(3'd5, din);
                    8'hfe: set_lamp(3'd2, din);
                    8'hf4: dac_en           <= din[15];
                    default: ; // 0x10, 0xcc, network: stub; 0xf6/0xf8 -> u_cpld
                endcase
            end
            // b4 data movement lives in the backing generate blocks; the
            // pointers advance here (write: always; read: on completion --
            // patch 0006 holds the read strobe through a stall, so the
            // external backing qualifies the advance with its hit)
            if (b4_wr_adv) ram_adr      <= ram_adr      + 25'd2;
            if (b4_rd_adv) ram_read_adr <= ram_read_adr + 25'd2;

        end
    end

    // ----- XC9536 CPLD: FPGA configuration port (0xf0-0xff) -----
    wire [15:0] cpld_status;
    k573dio_cpld u_cpld (
        .clk(clk), .rst(rst),
        .we(sel && we && (off[7:4] == 4'hf)), .off(off[3:0]), .din(din),
        .status(cpld_status), .fpga_done(fpga_cfg_done)
    );

    // read mux (combinational): model A (as before), then model B's differences
    reg [15:0] dout_a;
    always @(*) begin
        case (off)
            8'h02:   dout_a = 16'h0001;
            // Konami bitstream magic, mirrored over 0x80-0x9f and 0xd0-0xdf
            // (psx-spx "0x1f640090 ... Reading this register returns 0x1234")
            8'h80, 8'h82, 8'h84, 8'h86, 8'h88, 8'h8a, 8'h8c, 8'h8e,
            8'h90, 8'h92, 8'h94, 8'h96, 8'h98, 8'h9a, 8'h9c, 8'h9e,
            8'hd0, 8'hd2, 8'hd4, 8'hd6, 8'hd8, 8'hda, 8'hdc, 8'hde:
                     dout_a = 16'h1234;
            8'hc6, 8'hc8: dout_a = 16'h7654;    // psx-spx: unknown / FIFO reset reads
            8'ha0:   dout_a = mp3_start[31:16];
            8'ha2:   dout_a = mp3_start[15:0];
            8'ha4:   dout_a = mp3_end[31:16];
            8'ha6:   dout_a = mp3_end[15:0];
`ifndef MP3_COUNTER_STUB
            8'ha8:   dout_a = mp3_frame_counter[15:0];   // get_mp3_frame_count
            8'haa:   dout_a = mpeg_status;               // get_mpeg_ctrl
`endif
`ifndef DIO_I2C_STUB
            8'hac:   dout_a = {2'b00, mas_scl, mas_sda & ~mas_sda_pd, 12'b0};
`endif
            8'hae:   dout_a = fpga_ctrl_rb;    // get_fpga_ctrl: streaming status (bit 12)
            8'hb4:   dout_a = b4_rdata;
`ifndef MP3_COUNTER_STUB
            8'hca:   dout_a = fpga_counter_lat[31:16];    // mp3_counter_high_r (latched)
            8'hcc:   dout_a = mp3_pos_rep[15:0];          // mp3_counter_low_r (latches on read)
            8'hce:   dout_a = mp3_pos_rep[15:0] - mp3_diff_ref[15:0]; // mp3_counter_diff_r
`endif
            // 0xee: bit 12 = DS2401 bus, bit 8 = DS2433 bus (unfitted, pulled up).
            // 0xe0-0xec (the lamp registers, write-only) read the same 0x1100 that
            // 0xee returns with both buses idle: psx-spx 6785683 (2026-10-25,
            // readback from a configured board). Whether they mirror 0xee or hold a
            // constant is not stated; they are modelled as the mirror, which gives
            // 0x1100 in every state Konami's code can observe (it never reads them).
            8'he0, 8'he2, 8'he4, 8'he6, 8'he8, 8'hea, 8'hec, 8'hee:
                     dout_a = {3'b000, ow_line, 3'b000, ~ow2_master_low, 8'h00};
            // CPLD: incomplete decode, every register reads the 0xf6 status
            8'hf0, 8'hf2, 8'hf4, 8'hf6, 8'hf8, 8'hfa, 8'hfc, 8'hfe:
                     dout_a = cpld_status;
            default: dout_a = 16'h0000;        // 0x00/04/06/0a + FPGA/MAS/net stubs
        endcase
    end

    // Model B (bemani k573dio.cpp amap): "all registers default to 0xffff until FPGA
    // is fully running the firmware"; the unmapped ones stay 0xffff after it is;
    // 0xa0/a2 read the live stream address, 0xa4/a6 mirror 0xae (psx-spx agrees);
    // the counter reads are live; Solo Bass Mix's program reads 0x7654 at 0xca.
    // Not modelled: the 0xb0-0xbe RAM peek reads (no game reads them) -- 0xffff.
    always @(*) begin
        dout = dout_a;
        if (mb) begin
            if (b_unconf && off[7:4] != 4'hf)
                dout = 16'hffff;
            else case (off)
                8'h00, 8'h02, 8'h04, 8'h06, 8'h0a:
                         dout = 16'hffff;
`ifndef MB_MUT_A0_START
                8'ha0:   dout = {7'd0, mp3_cur_pos[24:16]};
                8'ha2:   dout = {mp3_cur_pos[15:1], 1'b0};
`endif
                8'ha4, 8'ha6:
                         dout = fpga_ctrl_rb;
                8'hb0, 8'hb2, 8'hb6, 8'hb8, 8'hba, 8'hbc, 8'hbe:
                         dout = 16'hffff;
                8'hc0, 8'hc2, 8'hc4:
                         dout = 16'h0000;      // network: no data, empty buffers
`ifndef MP3_COUNTER_STUB
                8'hca:   dout = b_sbm ? 16'h7654 : mp3_pos_rep[31:16];
                8'hce:   dout = mp3_sample_counter[15:0] - fpga_counter_lat[15:0];
`endif
                default: begin
                    // registers B maps that read as in A: 0x80-0x9f / 0xd0-0xdf (0x1234),
                    // 0xa8-0xae, 0xb4, 0xc6/c8 (0x7654), 0xcc, 0xe0-0xff; the rest
                    // (0x00-0x7f, 0xb0-0xbf peeks, 0xd? none) read 0xffff
                    if (!(off[7:5] == 3'b100 || off[7:4] == 4'hd || off[7:4] == 4'he ||
                          off[7:4] == 4'hf || (off >= 8'ha8 && off <= 8'haf) ||
                          off == 8'hb4 || off == 8'hc6 || off == 8'hc8 || off == 8'hcc))
                        dout = 16'hffff;
                end
            endcase
        end
    end

endmodule
