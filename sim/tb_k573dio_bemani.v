`timescale 1ns/1ps
// tb_k573dio_bemani -- model B of the Digital I/O registers (OSD "573 MP3 Board" =
// MAME (bemani)), stage 1: counters, status and readbacks. Each check cites the row
// of docs/2026-12-15-dio-mp3-bemani-model.md it pins and the line of 987123879113's
// bemani-branch k573dio.cpp it comes from. Phase A re-runs the same stimulus with
// the switch at MAME and checks that model A still behaves as before.
//
// Mutations (sim/Makefile), each RED here:
//   MB_MUT_SYNC_ANY      frame sync re-enables the counter without 0xae bit 15 (B1a)
//   MB_MUT_FRAME_RELOAD  setup writes clear the frame counter again (B2)
//   MB_MUT_NO_AE_RESET   0xae 13+14 rising does not clear the counter (B1b)
//   MB_MUT_NO_SOI_GATE   the counter runs with 0xe8 bit 13 clear (B1g)
//   MB_MUT_SBM_HIGH      Solo Bass Mix's 0xca reads the counter (B1d)
//   MB_MUT_A0_START      0xa0/0xa2 read the written start, not the live address (B6)
//   MB_MUT_2N1           the last word's low byte is dropped (B8)
//   MB_MUT_NO_END_CLEAR  the end of stream leaves bit 14 set (B8/B10)
//   MB_MUT_END_REARM     an end write re-arms the stream (B7)
//   MB_MUT_NO_MUTE       the MAS mute conditions are ignored (B12)
//   MB_MUT_CC_NO_DSYNC   a 0xcc write enables the counter before the stream's first frame (B1c)
module tb_k573dio_bemani;
    reg        clk = 0, rst = 1;
    reg        sel = 0, we = 0, re = 0;
    reg [7:0]  off = 0;
    reg [15:0] din = 0;
    wire [15:0] dout;
    reg        model_b = 1'b1;
    reg        sbm = 1'b0;
    reg        out_ready = 1'b0;
    wire [15:0] fctl, hctl, epoch;
    reg  [15:0] ep0;
    reg        fsync = 0, fidle = 0, tick = 0;
    integer    errors = 0;

    k573dio #(.RAM_WORDS(4096), .DS_SERIAL(48'hABCD_EF12_3456), .DS_CLK_HZ(1_000_000)) dut (
        .clk(clk), .rst(rst), .sel(sel), .off(off), .we(we), .re(re),
        .din(din), .dout(dout), .lamp(),
        .dio_wait(), .dac_en(), .cfg_ddrsbm(sbm), .chart_ofs_ms(5'd0), .mp3_model_b(model_b),
        .mem_rd_req(), .mem_rd_addr(), .mem_rd_q(64'd0), .mem_rd_ack(1'b0),
        .mem_wr_req(), .mem_wr_addr(), .mem_wr_data(), .mem_wr_ack(1'b0),
        .dbg_wfifo_ovf(), .dbg_dio_hi_write(), .dbg_wfifo_state(), .dbg_ram_adr(),
        .crypto_key1(), .crypto_key2(), .crypto_key3(),
        .mp3_start(), .mp3_end(), .fpga_ctrl(fctl), .network_id(), .hps_ctrl(hctl),
        .cfg_epoch(epoch), .gain_ll(), .gain_rr(), .gain_stb(), .mp3_cur_pos(),
        .mp3_out_ready(out_ready), .mp3_out_byte(), .mp3_out_valid(),
        .dec_frame_sync(fsync), .dec_frame_idle(fidle), .pcm_sample_tick(tick),
        .mp3_mute_b(mute_b), .cfg_b8(cfg_b8)
    );
    wire       mute_b;
    wire [7:0] cfg_b8;
    integer    nbytes = 0;
    always @(posedge clk) if (dut.mp3_out_valid && out_ready) nbytes = nbytes + 1;

    always #5 clk = ~clk;

    task wr(input [7:0] a, input [15:0] d); begin
        @(negedge clk); sel = 1; we = 1; off = a; din = d;
        @(negedge clk); sel = 0; we = 0;
    end endtask
    // a read held 3 cycles, as the EXP1 slave holds re; dout sampled while re is high
    task rd(input [7:0] a, output [15:0] d); begin
        @(negedge clk); sel = 1; re = 1; off = a;
        @(negedge clk); @(negedge clk); d = dout;
        @(negedge clk); sel = 0; re = 0;
        @(negedge clk);
    end endtask
    task chk(input [15:0] got, input [15:0] exp, input [8*64-1:0] what); begin
        if (got !== exp) begin
            $display("FAIL: %0s: got %04h, expected %04h", what, got, exp);
            errors = errors + 1;
        end else $display("  ok  %0s = %04h", what, got);
    end endtask
    task ticks(input integer n); integer i; begin
        for (i = 0; i < n; i = i + 1) begin
            @(negedge clk); tick = 1; @(negedge clk); tick = 0;
        end
    end endtask
    task sync1; begin @(negedge clk); fsync = 1; @(negedge clk); fsync = 0; end endtask
    task idle1; begin @(negedge clk); fidle = 1; @(negedge clk); fidle = 0; end endtask

    // XC9536 configuration with a synthetic bitstream: 0xff, preamble 0010, a 24-bit
    // length of 64 bits, then ones (k573dio_cpld.v parses the length from the header)
    task configure; integer i; reg [63:0] bits; begin
        wr(8'hf6, 16'h8000); wr(8'hf6, 16'hc000); wr(8'hf6, 16'hf000);
        repeat (100) @(negedge clk);
        bits = {8'hff, 4'b0010, 24'd64, 28'hfffffff};
        for (i = 63; i >= 0; i = i - 1) wr(8'hf8, {bits[i], 15'd0});
    end endtask

    task reset_dut(input b); begin
        model_b = b;
        rst = 1; repeat (4) @(negedge clk); rst = 0; @(negedge clk);
    end endtask

    reg [15:0] v, v2;
    integer i;
    initial begin
        // ===================== phase B =====================
        reset_dut(1'b1);

        // B4: unconfigured -> 0xffff below 0xf0, the CPLD still answers
        rd(8'ha8, v); chk(v, 16'hffff, "B4 0xa8 before the bitstream");
        rd(8'haa, v); chk(v, 16'hffff, "B4 0xaa before the bitstream");
        rd(8'hf6, v); chk(v & 16'hc000, 16'h8000, "B4 0xf6 (CPLD) still live");
        configure;
        rd(8'hf6, v); chk(v & 16'h3000, 16'h3000, "configured: DONE + /INIT");

        // B5: unmapped 0xffff, magic 0x1234 / 0x7654, network empty
        rd(8'h02, v); chk(v, 16'hffff, "B5 0x02 (A: 0x0001)");
        rd(8'h10, v); chk(v, 16'hffff, "B5 0x10");
        rd(8'h80, v); chk(v, 16'h1234, "B5 0x80 magic");
        rd(8'hc6, v); chk(v, 16'h7654, "B5 0xc6");
        rd(8'hc4, v); chk(v, 16'h0000, "B5 0xc4 network input empty");

        // B3: ENABLED always, CRC_ERROR at power-on, DEMAND = sink ready (0 here)
        rd(8'haa, v); chk(v, 16'ha000, "B3 0xaa after reset_fpga_state");

        // B1g: enabled at reset, but no SOI until 0xe8 bit 13
        ticks(7);
        rd(8'hcc, v); chk(v, 16'h0000, "B1g no SOI with 0xe8 bit 13 clear");
        wr(8'he8, 16'h2000);
        ticks(7);
        rd(8'hcc, v); chk(v, 16'h0007, "B1g SOI counted once 0xe8 bit 13 set");

        // B1a: a decode failure stops it; a frame sync re-enables only with 0xae bit 15
        idle1;
        rd(8'haa, v); chk(v, 16'ha000, "B3 0xaa after a failed decode (CRC_ERROR)");
        ticks(5);
        rd(8'hcc, v); chk(v, 16'h0007, "B1a stopped by the CRC error");
        sync1;                                     // 0xae bit 15 is clear
        rd(8'haa, v); chk(v, 16'hc000, "B3 0xaa after a decoded frame (PLAYING)");
        ticks(5);
        rd(8'hcc, v); chk(v, 16'h0007, "B1a frame sync without 0xae bit 15: still stopped");
        wr(8'hae, 16'h8000);
        sync1;
        ticks(5);
        rd(8'hcc, v); chk(v, 16'h000c, "B1a frame sync with 0xae bit 15: running");
        rd(8'ha8, v); chk(v, 16'h0001, "B2 frame counter counts with 0xae bit 15");

        // B1b / B2: setup writes reset neither counter
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0100); wr(8'ha8, 16'h1234);
        rd(8'hcc, v); chk(v, 16'h000c, "B1b setup writes keep the sample counter");
        rd(8'ha8, v); chk(v, 16'h0001, "B2 setup writes keep the frame counter");

        // B1b: 0xae writes that newly set bits 13 and 14 reset it (not sbm). The
        // window must hold the live address, or the stream ends at once (B8)
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0200);
        wr(8'hae, 16'he000);
        rd(8'hcc, v); chk(v, 16'h0000, "B1b 0xae 13+14 rising resets the counter");
        ticks(3);
        wr(8'hae, 16'he000);                       // already set: no reset
        rd(8'hcc, v); chk(v, 16'h0003, "B1b 0xae rewrite with 13+14 held: kept");
        wr(8'hae, 16'h8000);

        // B1c: 0xcc write resets; enabled = the stream status (not streaming -> 0)
        wr(8'hcc, 16'h5555);
        ticks(4);
        rd(8'hcc, v); chk(v, 16'h0000, "B1c 0xcc write: reset and stopped (not streaming)");
        sync1;
        ticks(4);
        rd(8'hcc, v); chk(v, 16'h0004, "B1c restarted by the next frame sync");

        // B1d/e: live high word; 0xcc read sets last
        ticks(70000);                              // past 0x10000
        rd(8'hcc, v);  rd(8'hca, v2);
        chk(v2, 16'h0001, "B1d 0xca live high word");
        chk(v, 16'h1174, "B1e 0xcc live low word (70004 = 0x11174)");

        // B1f: 0xce = counter - last, then the low 16 bits of both are cleared
        ticks(9);
        rd(8'hce, v); chk(v, 16'h0009, "B1f 0xce = counter - last");
        rd(8'hcc, v); chk(v, 16'h0000, "B1f 0xce cleared the counter's low word");
        rd(8'hca, v); chk(v, 16'h0001, "B1f ... and kept the high word");

        // B6: 0xa0/a2 = the live stream address, 0xa4/a6 = 0xae
        for (i = 0; i < 16; i = i + 1) wr(8'hb4, 16'h1111 * i[3:0]);   // RAM words 0..15
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0000);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0010);
        out_ready = 1'b1;
        wr(8'hae, 16'he000);
        repeat (20) @(negedge clk);
        rd(8'ha2, v);
        if (v == 16'h0000 || v > 16'h0010) begin
            $display("FAIL: B6 0xa2 should be the live address inside (0, 0x10], got %04h", v);
            errors = errors + 1;
        end else $display("  ok  B6 0xa2 live stream address = %04h (start 0)", v);
        out_ready = 1'b0;
        wr(8'ha6, 16'h0100);                       // window open again -> streaming
        rd(8'hae, v); rd(8'ha4, v2);
        chk(v2, v, "B6 0xa4 mirrors 0xae");
        rd(8'ha6, v2); chk(v2, v, "B6 0xa6 mirrors 0xae");

        // B1a/B1c: a 0xcc write just after the stream starts (DDR: 4 us after
        // PLAY+) does not enable the counter before the decoder's next frame
        wr(8'hae, 16'h8000);
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0000);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0400);
        sync1;                                     // the HPS decoded the head ahead
        wr(8'hae, 16'he000);                       // PLAY+
        wr(8'hcc, 16'h0000);
        rd(8'hae, v); chk(v, 16'h1000, "B1c streaming at the 0xcc write");
        ticks(6);
        rd(8'hcc, v); chk(v, 16'h0000, "B1c 0xcc at the song start: held until a frame");
        sync1;
        ticks(6);
        rd(8'hcc, v); chk(v, 16'h0006, "B1c ... and counting from the next frame sync");
        wr(8'hcc, 16'h0000);                       // mid-song: the decoder is in sync
        ticks(2);
        rd(8'hcc, v); chk(v, 16'h0002, "B1c 0xcc mid-song: reset, keeps counting");

        // ---------------- stage 2: the stream ----------------
        // B8: an 8-word window streams 16 bytes (A: 15), then the FPGA drops bit 14
        // itself: 0xae reads 0 and a rewrite of 0xe000 does not restart it
        wr(8'hae, 16'h8000);                       // stop (13 falls: has_ended clear)
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0000);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0010);
        nbytes = 0; out_ready = 1'b1;
        wr(8'hae, 16'he000);
        @(negedge clk); ep0 = epoch;
        chk(hctl & 16'he000, 16'he000, "B14 hps_ctrl while streaming: bits 15:13 as written");
        repeat (200) @(negedge clk);
        chk(nbytes[15:0], 16'd16, "B8 bytes streamed from an 8-word window (2N)");
        rd(8'hae, v); chk(v, 16'h0000, "B8 0xae after the end");
        chk({15'd0, dut.b_ended}, 16'd1, "B8 has_ended");
        // B14: the HPS sees the stream stop with the fabric (bemani clears bit 14 in
        // m_mpeg_ctrl at the end), with an epoch step so it re-reads the config
        chk(hctl & 16'he000, 16'ha000, "B14 hps_ctrl after the end: bit 14 cleared");
        chk(fctl & 16'he000, 16'he000, "B14 ... while fpga_ctrl keeps what the game wrote");
        if (epoch == ep0) begin $display("FAIL: B14 no cfg_epoch step at the end"); errors = errors + 1; end
        wr(8'ha6, 16'h0020);                       // B7: an end write -- no re-arm
        wr(8'hae, 16'he000);
        repeat (50) @(negedge clk);
        rd(8'hae, v); chk(v, 16'h0000, "B10 0xe000 again does not clear has_ended");
        chk(nbytes[15:0], 16'd16, "B10 ... and nothing more streams");
        chk(hctl & 16'he000, 16'ha000, "B14 0xe000 while ended: the HPS still sees no start");
        ep0 = epoch;
        wr(8'hae, 16'h8000);                       // bit 13 falls: has_ended cleared
        wr(8'hae, 16'he000);
        @(negedge clk);
        chk(hctl & 16'he000, 16'he000, "B14 the game's re-arm (8000, e000): the HPS sees the start");
        if (epoch == ep0) begin $display("FAIL: B14 no cfg_epoch step at the re-arm"); errors = errors + 1; end
        repeat (200) @(negedge clk);
        chk(nbytes[15:0], 16'd32, "B7/B10 resumed from the live address to the new end");
        rd(8'ha2, v); chk(v, 16'h0020, "B7 live address at the new end");
        // B14: ddr4mps' next song -- the setup comes while the last stream has ended,
        // the start (0xae 8000 .. e000) about a second later: only the start may
        // show the HPS bit 14
        repeat (20) @(negedge clk);
        chk({15'd0, dut.b_ended}, 16'd1, "B14 ended again");
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0040);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0050);
        repeat (20) @(negedge clk);
        chk(hctl & 16'he000, 16'ha000, "B14 a setup write while ended: the HPS sees no start");
        wr(8'hae, 16'h8000); wr(8'hae, 16'he000);
        @(negedge clk);
        chk(hctl & 16'he000, 16'he000, "B14 ... the start does");
        repeat (200) @(negedge clk);

        // B7: an end write mid-stream does not move the live address
        wr(8'hae, 16'h8000);
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0040);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0080);
        wr(8'hae, 16'he000);
        repeat (30) @(negedge clk);
        out_ready = 1'b0;
        repeat (10) @(negedge clk);
        rd(8'ha2, v);
        wr(8'ha6, 16'h00c0);
        repeat (10) @(negedge clk);
        rd(8'ha2, v2); chk(v2, v, "B7 end write keeps the live address");
        if (v == 16'h0040) begin
            $display("FAIL: B7 the stream did not move before the end write");
            errors = errors + 1;
        end
        // cfg_b8: {model B, count of a0/a2/a8/ea/ec writes}; end writes do not count
        v = {8'd0, cfg_b8};
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0100);
        chk({8'd0, cfg_b8}, v, "B7 cfg_b8: end writes do not count");
        wr(8'ha8, 16'h1111);
        chk({8'd0, cfg_b8[7], 7'd0}, 16'h0080, "B7 cfg_b8 bit 7 = model B");
        chk({9'd0, cfg_b8[6:0]}, {9'd0, v[6:0] + 7'd1}, "B7 cfg_b8 counts a key write");

        // B12: MP3 mute while 0xe8 bit 13 or 0xae bit 13 is clear
        chk({15'd0, mute_b}, 16'd0, "B12 not muted (0xe8 b13, 0xae b13 set)");
        wr(8'hae, 16'h4000);
        chk({15'd0, mute_b}, 16'd1, "B12 muted with 0xae bit 13 clear");
        wr(8'hae, 16'he000); wr(8'he8, 16'h0000);
        chk({15'd0, mute_b}, 16'd1, "B12 muted with 0xe8 bit 13 clear");
        wr(8'he8, 16'h2000);

        // B1d: Solo Bass Mix's program reads 0x7654 at 0xca, and its 0xae write keeps
        // the counter
        sbm = 1'b1;
        reset_dut(1'b1); configure; wr(8'he8, 16'h2000);
        ticks(6);
        rd(8'hca, v); chk(v, 16'h7654, "B1d sbm 0xca = 0x7654");
        wr(8'hae, 16'he000);
        rd(8'hcc, v); chk(v, 16'h0006, "B1b sbm 0xae 13+14 rising keeps the counter");
        wr(8'hcc, 16'h0000);                       // sbm: reset but keeps running
        ticks(2);
        rd(8'hcc, v); chk(v, 16'h0002, "B1c sbm 0xcc write: reset, still running");
        sbm = 1'b0;

        // ===================== phase A (unchanged) =====================
        reset_dut(1'b0);
        rd(8'h02, v); chk(v, 16'h0001, "A 0x02");
        rd(8'haa, v); chk(v, 16'h0000, "A 0xaa at reset");
        rd(8'ha8, v); chk(v, 16'h0000, "A 0xa8 live without a bitstream");
        ticks(5);
        rd(8'hcc, v); chk(v, 16'h0000, "A counter disarmed until the first frame sync");
        wr(8'hae, 16'h8000);
        sync1; ticks(5); sync1;
        rd(8'hcc, v); chk(v, 16'h0005, "A counter armed by the first frame sync");
        rd(8'ha8, v); chk(v, 16'h0002, "A frame counter");
        wr(8'ha2, 16'h0040);
        rd(8'ha8, v); chk(v, 16'h0000, "A setup write clears the frame counter");
        rd(8'hcc, v); chk(v, 16'h0000, "A setup write clears the sample counter");
        rd(8'ha2, v); chk(v, 16'h0040, "A 0xa2 reads the written start");
        wr(8'hae, 16'h8000);
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0000);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0010);
        nbytes = 0; out_ready = 1'b1;
        wr(8'hae, 16'he000);
        repeat (200) @(negedge clk);
        chk(nbytes[15:0], 16'd15, "A bytes from an 8-word window (2N-1)");
        chk({8'd0, cfg_b8[7], 7'd0}, 16'h0000, "A cfg_b8 bit 7 = 0");
        chk({15'd0, mute_b}, 16'd0, "A never muted by the B rule");
        chk(hctl, fctl, "A hps_ctrl == fpga_ctrl");
        // A: the setup-write count goes to the HPS too (all setup writes, the end
        // included); an enable write does not count (the third-loop stutter fix)
        begin : acnt
            reg [6:0] n0;
            n0 = cfg_b8[6:0];
            wr(8'hae, 16'h2000); wr(8'hae, 16'ha000); wr(8'hae, 16'h8000); wr(8'hae, 16'he000);
            chk({9'd0, cfg_b8[6:0]}, {9'd0, n0}, "A enable writes do not count");
            wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0000); wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0010);
            wr(8'ha8, 16'h0001); wr(8'hea, 16'h0002); wr(8'hec, 16'h0003);
            chk({9'd0, cfg_b8[6:0]}, {9'd0, n0 + 7'd7}, "A setup writes count, end writes included");
            chk({8'd0, cfg_b8[7], 7'd0}, 16'h0000, "A cfg_b8 bit 7 still 0");
        end

        if (errors == 0) $display("RESULT: PASS");
        else             $display("RESULT: FAIL (%0d)", errors);
        $finish;
    end
endmodule
