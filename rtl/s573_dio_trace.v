// s573_dio_trace.v -- DIO register/event recorder (2026-12-09, mp3-board branch;
// ported to the 573 MP3 Board option 2026-12-17 for the MAME (bemani) DDR questions:
// previews that stop looping, the pause at AM-3P's end, the remaining early sync).
// Debug probe: instantiated only with `S573_DIO_TRACE` (system573_top); without it
// the read-out reads 0 and the firmware logs nothing.
//
// 2026-12-17 changes: the window also opens on end writes (0xa4/0xa6) and 0xae
// writes; the status reads 0xaa (bits 15:13) and 0xa4/a6/ae are kept change-only AT
// ALL TIMES, not only in the window (preview loops are ~10 s); kind 6 is now END -- model B's
// has_ended rising (state[0]) -- instead of the board model's DAC mark; state is
// {model B, counter held, streaming (0xae bit 12), has_ended}. Kind 7 AUD (later the
// same day): the first real sample at the DAC after each stream start, so the
// counter release can be measured against the music in both models.
//
// Why: in ddr4mp the board model's chart sync is ~one MPEG frame early while the
// MAME model's (an accident of when the HPS pays out frame syncs) plays right. No
// document says on which frame the game expects the 0xcc counter to start; this
// records what the game actually writes and polls around a song start, and when the
// model's PI4 / frame syncs and counter release happen, so the answer is a log line.
//
// Entry, 64 bits, one per event, in a 256-deep ring:
//   [63:32] t_us   microseconds since reset (fractional accumulator, exact on average)
//   [31:24] off    register offset (W/R), 0 for internal events
//   [23:20] kind   0 W  write          data = value written
//                  1 R  read           data = value returned
//                  2 frame sync (HPS) data = 0xa8 frame count after it
//                  3 counter released  data = counter low 16 bits
//                  4 streaming up      (0xae bit 12)  data = fpga_ctrl (0xae as written)
//                  5 streaming down    data = fpga_ctrl
//                  6 END: model B's has_ended rose  data = counter low 16 bits
//                  7 AUD: the first PCM sample reached the DAC after streaming
//                    went up (pcm_sample_tick: real samples only)
//                                      data = counter low 16 bits
//   [19:16] state  {model B, counter held, streaming (0xae bit 12), has_ended}
//   [15:0]  data
//
// What is kept (the bus is busy -- DRAM uploads and lamp writes would fill the ring):
//   writes: the MP3 feeder and counter registers only -- 0xa0-0xae except 0xac, 0xba,
//           0xcc, 0xe8, 0xea, 0xec. Not 0xac: the MAS3507D's I2C is bit-banged there
//           (thousands of writes a second), so I2C traffic is NOT traced. Not the DRAM
//           (0xb0-0xbe), lamps, DS2401 or bitstream upload.
//   reads, always: 0xaa (bits 15:13; bit 12 DEMAND follows the HPS byte by byte) and
//           0xa4/0xa6/0xae when the value differs from the last one kept for that
//           register.
//   reads, and frame syncs, only inside a WINDOW opened by a start/end-address write
//   (0xa0-0xa6), a 0xae write or a 0xcc write and lasting WINDOW_US: 0xa8 when it
//   changed; 0xca/0xcc/0xce every read; frame syncs every one.
//   counter release, stream start/stop and END: always.
//
// Read-out (CMD_573_DIOTRACE, s573_hps_ext): count = entries written since reset
// (16-bit, wraps); rd_addr = {entry index[7:0], word[1:0]}, word 0 = bits 15:0 ..
// word 3 = bits 63:48; rd_data is valid the cycle after rd_addr.

module s573_dio_trace #(
    parameter integer CLK_HZ    = 33_868_800,
    parameter integer WINDOW_US = 3_000_000
)(
    input  wire        clk,
    input  wire        rst,
    // the DIO bus as k573dio sees it
    input  wire        sel,
    input  wire [7:0]  off,
    input  wire        we,
    input  wire        re,
    input  wire [15:0] din,
    input  wire [15:0] dout,
    // k573dio state
    input  wire [3:0]  state,      // {model B, counter held, streaming, has_ended}
    input  wire        fsync,      // HPS frame sync (dec_frame_sync), 1 cycle
    input  wire [15:0] frames,     // frame count after fsync
    input  wire [15:0] cnt_lo,     // the sample counter, low 16 bits
    input  wire        aud,        // a real PCM sample went to the DAC (1 cycle)
    input  wire [15:0] fpga_ctrl,
    // read-out
    input  wire [9:0]  rd_addr,
    output reg  [15:0] rd_data,
    output reg  [15:0] count
);
    // ---- microsecond time ----
    reg [31:0] t_us;
    reg [31:0] acc;
    always @(posedge clk) begin
        if (rst) begin t_us <= 32'd0; acc <= 32'd0; end
        else if (acc + 32'd1_000_000 >= CLK_HZ) begin
            acc  <= acc + 32'd1_000_000 - CLK_HZ;
            t_us <= t_us + 32'd1;
        end else acc <= acc + 32'd1_000_000;
    end

    // ---- access edges: a write is logged when it starts, a read when it ends ----
    wire wr = sel && we;
    wire rd = sel && re;
    reg        wr_q, rd_q;
    reg [7:0]  rd_off;
    reg [15:0] rd_val;
    always @(posedge clk) begin
        if (rst) begin wr_q <= 1'b0; rd_q <= 1'b0; rd_off <= 8'd0; rd_val <= 16'd0; end
        else begin
            wr_q <= wr; rd_q <= rd;
            if (rd) begin rd_off <= off; rd_val <= dout; end
        end
    end
    wire wr_start = wr && !wr_q;
    wire rd_end   = rd_q && !rd;

    wire wr_keep = (off >= 8'ha0 && off <= 8'hae && off != 8'hac) ||
                   off == 8'hba || off == 8'hcc || off == 8'he8 || off == 8'hea || off == 8'hec;
    wire opens   = wr_start && (off == 8'ha0 || off == 8'ha2 || off == 8'ha4 || off == 8'ha6 ||
                                off == 8'hae || off == 8'hcc);

    // ---- the window ----
    reg [31:0] win_end;
    reg        win;
    always @(posedge clk) begin
        if (rst) begin win <= 1'b0; win_end <= 32'd0; end
        else if (opens) begin win <= 1'b1; win_end <= t_us + WINDOW_US; end
        else if (win && t_us == win_end) win <= 1'b0;
    end

    // ---- change-only status reads ----
    reg [15:0] last_aa, last_ae, last_a8;
    wire is_aa = rd_off == 8'haa;
    wire is_ae = rd_off == 8'ha4 || rd_off == 8'ha6 || rd_off == 8'hae;
    wire is_a8 = rd_off == 8'ha8;
    wire is_ct = rd_off == 8'hca || rd_off == 8'hcc || rd_off == 8'hce;
    // 0xaa: bits 15:13 only -- bit 12 (DEMAND) follows the HPS credit byte by byte
    // 0xa8 (the frame count) changes every frame: in the window only, like 0xca-0xce
    wire rd_keep = (is_aa && rd_val[15:13] != last_aa[15:13]) || (is_ae && rd_val != last_ae) ||
                   (win && ((is_a8 && rd_val != last_a8) || is_ct));
    always @(posedge clk) begin
        if (rst) begin last_aa <= 16'hffff; last_ae <= 16'hffff; last_a8 <= 16'hffff; end
        else if (rd_end && rd_keep) begin
            if (is_aa) last_aa <= rd_val;
            if (is_ae) last_ae <= rd_val;
            if (is_a8) last_a8 <= rd_val;
        end
    end

    // ---- internal events ----
    reg held_q, play_q, fsync_q, end_q;
    always @(posedge clk) begin
        if (rst) begin held_q <= 1'b0; play_q <= 1'b0; fsync_q <= 1'b0; end_q <= 1'b0; end
        else begin held_q <= state[2]; play_q <= state[1]; fsync_q <= fsync; end_q <= state[0]; end
    end
    wire dac = state[0] && !end_q;     // has_ended rose (kind 6 END; name kept from the DAC event)
    // kind 7 AUD: armed when streaming goes up, fired by the next real sample
    reg aud_arm;
    always @(posedge clk) begin
        if (rst) aud_arm <= 1'b0;
        else if (play_up) aud_arm <= 1'b1;
        else if (aud) aud_arm <= 1'b0;
    end
    wire aud_first = aud && aud_arm && !play_up;
    wire released = held_q && !state[2];
    wire play_up  = !play_q && state[1];
    wire play_dn  = play_q && !state[1];

    // ---- internal events wait in a pending flag (data captured when they happen)
    //      until a cycle with no bus access to log: a PI4 and the counter release it
    //      causes land in the SAME cycle, and both must be kept. The bus is never
    //      busy two cycles in a row here, so the wait (and the timestamp error) is a
    //      few clocks, well under a microsecond. ----
    reg        p_fs, p_rel, p_up, p_dn, p_dac, p_aud;
    reg [15:0] d_fs, d_rel, d_up, d_dn, d_dac, d_aud;
    reg        ev;
    reg [7:0]  ev_off;
    reg [3:0]  ev_kind;
    reg [15:0] ev_data;
    reg [2:0]  take;     // 0 none, 1 fs, 2 rel, 3 up, 4 dn, 5 dac (END), 6 aud
    always @(*) begin
        ev = 1'b1; ev_off = 8'd0; ev_kind = 4'd0; ev_data = 16'd0; take = 3'd0;
        if (wr_start && wr_keep)      begin ev_off = off;    ev_kind = 4'd0; ev_data = din;    end
        else if (rd_end && rd_keep)   begin ev_off = rd_off; ev_kind = 4'd1; ev_data = rd_val; end
        else if (p_fs)                begin ev_kind = 4'd2; ev_data = d_fs;  take = 3'd1; end
        else if (p_rel)               begin ev_kind = 4'd3; ev_data = d_rel; take = 3'd2; end
        else if (p_up)                begin ev_kind = 4'd4; ev_data = d_up;  take = 3'd3; end
        else if (p_dn)                begin ev_kind = 4'd5; ev_data = d_dn;  take = 3'd4; end
        else if (p_dac)               begin ev_kind = 4'd6; ev_data = d_dac; take = 3'd5; end
        else if (p_aud)               begin ev_kind = 4'd7; ev_data = d_aud; take = 3'd6; end
        else ev = 1'b0;
    end
    always @(posedge clk) begin
        if (rst) begin
            p_fs <= 1'b0; p_rel <= 1'b0; p_up <= 1'b0; p_dn <= 1'b0; p_dac <= 1'b0; p_aud <= 1'b0;
            d_fs <= 16'd0; d_rel <= 16'd0; d_up <= 16'd0; d_dn <= 16'd0; d_dac <= 16'd0; d_aud <= 16'd0;
        end else begin
            // a cycle late, so the frame count is the one AFTER this sync
            if (fsync_q && win) begin p_fs  <= 1'b1; d_fs  <= frames;    end else if (take == 3'd1) p_fs  <= 1'b0;
            if (released)       begin p_rel <= 1'b1; d_rel <= cnt_lo;    end else if (take == 3'd2) p_rel <= 1'b0;
            if (play_up)        begin p_up  <= 1'b1; d_up  <= fpga_ctrl; end else if (take == 3'd3) p_up  <= 1'b0;
            if (play_dn)        begin p_dn  <= 1'b1; d_dn  <= fpga_ctrl; end else if (take == 3'd4) p_dn  <= 1'b0;
            if (dac)            begin p_dac <= 1'b1; d_dac <= cnt_lo;    end else if (take == 3'd5) p_dac <= 1'b0;
            if (aud_first)      begin p_aud <= 1'b1; d_aud <= cnt_lo;    end else if (take == 3'd6) p_aud <= 1'b0;
        end
    end

    // ---- the ring (M10K) ----
    reg [63:0] ring [0:255];
    reg [63:0] q;
    reg [1:0]  word_q;
    always @(posedge clk) begin
        if (rst) count <= 16'd0;
        else if (ev) begin
            ring[count[7:0]] <= {t_us, ev_off, ev_kind, state, ev_data};
            count <= count + 16'd1;
        end
        q      <= ring[rd_addr[9:2]];
        word_q <= rd_addr[1:0];
    end
    always @(*) begin
        case (word_q)
            2'd0: rd_data = q[15:0];
            2'd1: rd_data = q[31:16];
            2'd2: rd_data = q[47:32];
            default: rd_data = q[63:48];
        endcase
    end
endmodule
