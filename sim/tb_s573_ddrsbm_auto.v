`timescale 1ns/1ps
// tb_s573_ddrsbm_auto.v - the MP3 descramble scheme follows the TITLE, set by
// MiSTer_System573, not an OSD option (2026-12-07).
//
// MAME: only the `ddrsbm` machine (DDR Solo Bass Mix) calls
// k573dio->set_ddrsbm_fpga(true) (ksys573.cpp), which switches k573fpga's MP3
// decrypt (decrypt_ddrsbm, key3 = 0) and its counter. The core had that as OSD
// option O[101] "573 MP3 Descramble", set by hand. Now MiSTer_System573, which
// knows the launched title, sends it as CMD_573_CTRL word2 bit0 -- the bit the
// mailbox always reserved for it -- and emu.sv wires s573_hps_ext's ctrl_flags[0]
// to every cfg_ddrsbm (k573dio and the mailbox's own MP3CFG echo).
//
// REAL modules: s573_hps_ext (the mailbox, driven over its SPI protocol) and
// k573dio (the DIO board, with its streamer), connected as emu.sv connects them
// (sim/check_emu_ddrsbm.py holds emu.sv to that wiring). The HPS side is a model
// of what s573mp3.cpp does each poll: CMD_573_CTRL with ctrl_flags, CMD_573_MP3CFG
// when the epoch moves.
//   A  ctrl_flags bit0 = 1 -> k573dio's streamer runs the ddrsbm scheme, the
//      config epoch moves (the HPS re-reads its key schedule -- without that it
//      descrambles to noise), and MP3CFG word8 bit0 reports it.
//   B  the drain bit toggling (bit1) leaves the scheme and the epoch alone.
//   C  a core soft reset clears ctrl_flags (scheme 0); the HPS's next CTRL
//      exchange puts it back, and the epoch moves again.
//   D  ctrl_flags bit0 = 0 (any other title) -> the default scheme, epoch moves.
// `make DDRSBM_OSD=1 s573_ddrsbm_auto` wires cfg_ddrsbm from an OSD register
// instead (the old wiring, left at its default as no one opened the OSD): RED.
module tb_s573_ddrsbm_auto;
    reg clk = 0, rst = 1;
    always #5 clk = ~clk;
    integer errors = 0;

    task chk(input cond, input [511:0] name);
        begin if (!cond) begin $display("FAIL: %0s", name); errors = errors + 1; end end
    endtask

    // ---- EXT_BUS / SPI model (as tb_s573_hps_ext) ----
    reg  [15:0] tb_din = 0;
    reg         tb_strobe = 0, tb_enable = 0;
    wire [35:0] EXT_BUS;
    assign EXT_BUS[31:16] = tb_din;
    assign EXT_BUS[33]    = tb_strobe;
    assign EXT_BUS[34]    = tb_enable;
    assign EXT_BUS[35]    = 1'b0;
    wire [15:0] hps_dout = EXT_BUS[15:0];

    task spi_begin; begin @(negedge clk); tb_enable = 1; @(negedge clk); end endtask
    task spi_end;   begin @(negedge clk); tb_enable = 0; repeat (2) @(negedge clk); end endtask
    task spi_word(input [15:0] din, output [15:0] dout);
        begin
            @(negedge clk); tb_din = din; tb_strobe = 1;
            @(negedge clk); tb_strobe = 0;
            @(negedge clk); dout = hps_dout;
        end
    endtask

    // ---- the fabric, wired as emu.sv ----
    wire [15:0] mp3_ctrl_flags;
    wire [15:0] dio_key1, dio_key2, dio_key3, dio_cfg_epoch, dio_fpga_ctrl;
    wire [31:0] dio_mp3_start, dio_mp3_end;
    wire [24:0] dio_mp3_cur_pos;
`ifdef DDRSBM_OSD
    reg  osd_101 = 1'b0;                 // the old O[101]: nobody set it for this launch
    wire cfg_ddrsbm = osd_101;
`else
    wire cfg_ddrsbm = mp3_ctrl_flags[0]; // emu.sv: set by MiSTer_System573 per title
`endif

    reg        sel = 0, we = 0, re = 0;
    reg [7:0]  off = 0;
    reg [15:0] din = 0;
    k573dio #(.RAM_WORDS(4096), .DS_SERIAL(48'hABCD_EF12_3456), .DS_CLK_HZ(1_000_000)) dio (
        .clk(clk), .rst(rst), .sel(sel), .off(off), .we(we), .re(re),
        .din(din), .dout(), .lamp(),
        .dio_wait(), .cfg_ddrsbm(cfg_ddrsbm), .chart_ofs_ms(5'd0), .mp3_model_b(1'b0),
        .mem_rd_req(), .mem_rd_addr(), .mem_rd_q(64'd0), .mem_rd_ack(1'b0),
        .mem_wr_req(), .mem_wr_addr(), .mem_wr_data(), .mem_wr_ack(1'b0),
        .dbg_wfifo_ovf(),
        .crypto_key1(dio_key1), .crypto_key2(dio_key2), .crypto_key3(dio_key3),
        .mp3_start(dio_mp3_start), .mp3_end(dio_mp3_end),
        .fpga_ctrl(dio_fpga_ctrl), .network_id(),
        .cfg_epoch(dio_cfg_epoch), .mp3_cur_pos(dio_mp3_cur_pos),
        .mp3_out_ready(1'b1), .mp3_out_byte(), .mp3_out_valid(),
        .dec_frame_sync(1'b0), .dec_frame_idle(1'b0), .pcm_sample_tick(1'b0)
    );

    wire [15:0] hps_pcm_wr, hps_cons_bytes;
    s573_hps_ext hps (
        .clk_sys(clk), .rst(rst), .EXT_BUS(EXT_BUS), .heartbeat(),
        .fab_pcm_rd(16'd0), .hps_pcm_wr(hps_pcm_wr),
        .fab_pos_lo(dio_mp3_cur_pos[16:1]), .cfg_epoch(dio_cfg_epoch), .hps_cons_bytes(hps_cons_bytes),
        .mp3_start(dio_mp3_start[24:0]), .mp3_end(dio_mp3_end[24:0]),
        .mp3_key1(dio_key1), .mp3_key2(dio_key2), .mp3_key3(dio_key3),
        .cfg_ddrsbm(cfg_ddrsbm), .fpga_ctrl_en(dio_fpga_ctrl[15:13]),
        .status_flags({15'd0, cfg_ddrsbm}), .underrun_cnt(16'd0), .buf_level(16'd0),
        .stage_dbg(48'h0), .stage_trace_addr(), .stage_trace_data(16'h0), .stage_trace_count(8'd0),
        .pcprof_addr(), .pcprof_data(16'd0), .pcprof_samples(16'd0),
        .pcprof_ram_hi(16'd0), .pcprof_bios(16'd0), .pcprof_other(16'd0),
        .wio_stb(), .wio_idx(), .wio_din(), .wio_dout(16'd0),
        .sio1_stb(), .sio1_idx(), .sio1_din(), .sio1_dout(16'd0),
        .snac_dbg(128'd0),
        .ctrl_flags(mp3_ctrl_flags), .dec_frame_sync(), .dec_frame_idle(), .evt_ovf()
    );

    // ---- the HPS, as s573mp3.cpp: one CTRL exchange; MP3CFG word0 (epoch) + word8 ----
    reg [15:0] r, ep_cfg, w8;
    integer k;
    task hps_ctrl(input [15:0] flags);
        begin
            spi_begin;
            spi_word(16'h006A, r);         // word0 up: baselines
            spi_word(r, r);                // word1 down: echo them (zero delta)
            spi_word(flags, r);            // word2 down: ctrl_flags
            spi_end;
            repeat (10) @(negedge clk);
        end
    endtask
    task hps_mp3cfg;
        begin
            spi_begin;
            spi_word(16'h006B, ep_cfg);    // word0: cfg_epoch
            for (k = 1; k <= 8; k = k + 1) spi_word(16'h0000, w8);   // ends on word8
            spi_end;
        end
    endtask

    reg [15:0] ep0;
    initial begin
        repeat (8) @(negedge clk);
        rst = 0;
        repeat (8) @(negedge clk);

        // A: Solo Bass Mix launched -- MiSTer_System573 sets bit0
        hps_mp3cfg; ep0 = ep_cfg;
        chk(w8[0] == 1'b0, "A0: power-up: default scheme");
        hps_ctrl(16'h0001);
        chk(dio.u_stream.ddrsbm == 1'b1, "A: k573dio's streamer runs the ddrsbm scheme");
        hps_mp3cfg;
        chk(ep_cfg != ep0, "A: the config epoch moved (the HPS re-reads its key schedule)");
        chk(w8[0] == 1'b1, "A: MP3CFG word8 bit0 reports the ddrsbm scheme");

        // B: drain on and off: neither the scheme nor the epoch moves
        ep0 = ep_cfg;
        hps_ctrl(16'h0003);
        hps_ctrl(16'h0001);
        hps_mp3cfg;
        chk(ep_cfg == ep0, "B: drain_en toggling leaves the epoch alone");
        chk(w8[0] == 1'b1 && dio.u_stream.ddrsbm == 1'b1, "B: still the ddrsbm scheme");

        // C: core soft reset clears ctrl_flags; the HPS puts bit0 back
        @(negedge clk) rst = 1; repeat (4) @(negedge clk); rst = 0; repeat (4) @(negedge clk);
        chk(mp3_ctrl_flags == 16'h0000, "C: reset cleared ctrl_flags");
        hps_mp3cfg; ep0 = ep_cfg;
        hps_ctrl(16'h0001);
        hps_mp3cfg;
        chk(w8[0] == 1'b1 && dio.u_stream.ddrsbm == 1'b1, "C: the HPS's next exchange restored the ddrsbm scheme");
        chk(ep_cfg != ep0, "C: and the epoch moved");

        // D: any other title -- bit0 = 0
        ep0 = ep_cfg;
        hps_ctrl(16'h0000);
        hps_mp3cfg;
        chk(w8[0] == 1'b0 && dio.u_stream.ddrsbm == 1'b0, "D: another title: default scheme");
        chk(ep_cfg != ep0, "D: the epoch moved");

        if (errors == 0) $display("RESULT: PASS");
        else             $display("RESULT: FAIL (%0d)", errors);
        $finish;
    end
endmodule
