`timescale 1ns/1ps
// tb_s573_mp3_rearm.v -- k573dio + s573_mp3_credit with the HPS's credit reports,
// through ddr4mps' preview restart, in both 573 MP3 Board models.
//
// The fabric's cur advances only by the bytes the HPS reports as consumed, and
// 0xae bit 12 ("still streaming") falls only when cur reaches the end; the game
// restarts a preview only after it has fallen. The HPS restarts its byte count
// when it re-arms -- on a counted setup write (cfg_b8[6:0]) -- and its first
// report after a re-arm is last-sent + 1 (s573_core_cons_word / cons_ofs). The
// credit must rebaseline on exactly those re-arms. Session 88 (2026-12-20): with
// model A still rebaselining on cfg_epoch, ddr4mps' 0xae burst after the setup
// (2000 a000 a000 8000 a000 a000 a000 e000) swallowed the first real report, cur
// stopped short, bit 12 never fell and the preview played once.
//
// Per model: phase 0 measures the stream length L with ample credit; phase 1 plays
// the preview the way the game and the HPS do -- setup, the HPS's re-arm marker,
// the 0xae burst, then reports in steps up to exactly L -- and requires bit 12 to
// fall and cur to reach the end. RED: `make MB_MUT=A_CREDIT_CFGEPOCH s573_mp3_rearm`.
module tb_s573_mp3_rearm;
    reg        clk = 0, rst = 1;
    reg        sel = 0, we = 0, re = 0;
    reg [7:0]  off = 0;
    reg [15:0] din = 0;
    reg        model_b = 1'b0;
    reg [15:0] hps_cons = 16'd0;
    wire [15:0] dout, credit_epoch, cfg_epoch;
    wire [7:0]  cfg_b8;
    wire [24:0] cur_pos;
    wire        out_valid, out_ready;
    integer errors = 0;

    k573dio #(.RAM_WORDS(4096), .DS_CLK_HZ(1_000_000)) dio (
        .clk(clk), .rst(rst), .sel(sel), .off(off), .we(we), .re(re),
        .din(din), .dout(dout), .lamp(),
        .dio_wait(), .dac_en(), .cfg_ddrsbm(1'b0), .chart_ofs_ms(5'd0), .mp3_model_b(model_b),
        .mem_rd_req(), .mem_rd_addr(), .mem_rd_q(64'd0), .mem_rd_ack(1'b0),
        .mem_wr_req(), .mem_wr_addr(), .mem_wr_data(), .mem_wr_ack(1'b0),
        .dbg_wfifo_ovf(), .dbg_dio_hi_write(), .dbg_wfifo_state(), .dbg_ram_adr(),
        .crypto_key1(), .crypto_key2(), .crypto_key3(), .mp3_start(), .mp3_end(),
        .fpga_ctrl(), .network_id(), .hps_ctrl(), .credit_epoch(credit_epoch),
        .cfg_epoch(cfg_epoch), .gain_ll(), .gain_rr(), .gain_stb(),
        .mp3_cur_pos(cur_pos), .mp3_out_ready(out_ready), .mp3_out_byte(), .mp3_out_valid(out_valid),
        .dec_frame_sync(1'b0), .dec_frame_idle(1'b0), .pcm_sample_tick(1'b0),
        .mp3_mute_b(), .cfg_b8(cfg_b8),
        .trc_state(), .trc_fsync(), .trc_frames(), .trc_cnt(), .trc_aud()
    );
    s573_mp3_credit #(.CRED_W(16)) cred (
        .clk(clk), .rst(rst), .hps_cons_bytes(hps_cons), .cfg_epoch(credit_epoch),
        .out_valid(out_valid), .out_ready(out_ready), .credit(), .cred_ovf()
    );
    always #5 clk = ~clk;

    task wr(input [7:0] a, input [15:0] d);
        begin @(negedge clk); sel=1; we=1; off=a; din=d; @(negedge clk); sel=0; we=0; end
    endtask
    task rd(input [7:0] a, output [15:0] v);
        begin @(negedge clk); sel=1; re=1; off=a; @(negedge clk); @(negedge clk); v = dout; @(negedge clk); sel=0; re=0; @(negedge clk); end
    endtask
    task configure; integer i; reg [63:0] bits; begin
        wr(8'hf6, 16'h8000); wr(8'hf6, 16'hc000); wr(8'hf6, 16'hf000);
        repeat (100) @(negedge clk);
        bits = {8'hff, 4'b0010, 24'd64, 28'hfffffff};
        for (i = 63; i >= 0; i = i - 1) wr(8'hf8, {bits[i], 15'd0});
    end endtask
    task setup; begin        // the preview window, as ddr4mps writes it
        wr(8'ha0, 16'h0000); wr(8'ha2, 16'h0100);
        wr(8'ha4, 16'h0000); wr(8'ha6, 16'h0120);
        wr(8'ha8, 16'h58ec); wr(8'hea, 16'h7bd3); wr(8'hec, 16'h0052);
    end endtask
    task burst; begin        // ddr4mps' 0xae stop/start burst
        wr(8'hae, 16'h2000); wr(8'hae, 16'ha000); wr(8'hae, 16'ha000); wr(8'hae, 16'h8000);
        wr(8'hae, 16'ha000); wr(8'hae, 16'ha000); wr(8'hae, 16'ha000); wr(8'hae, 16'he000);
    end endtask

    // byte counter for phase 0
    integer nbytes = 0;
    always @(posedge clk) if (out_valid && out_ready) nbytes = nbytes + 1;

    task run_model(input mb, input [8*8-1:0] name);
        integer L, played, k;
        reg [15:0] v, last_sent;
        begin
            rst = 1; model_b = mb; hps_cons = 16'd0; repeat (4) @(negedge clk); rst = 0; repeat (2) @(negedge clk);
            if (mb) configure;               // model A streams without a bitstream here (as tb_k573dio_bemani phase A)
            // ---- phase 0: the stream length with ample credit ----
            setup; @(negedge clk); hps_cons = hps_cons + 16'd1;       // the re-arm marker
            repeat (20) @(negedge clk);
            nbytes = 0;
            burst;
            repeat (20) @(negedge clk);
            hps_cons = hps_cons + 16'd4000;                           // far more than the window
            repeat (2000) @(negedge clk);
            L = nbytes;
            rd(8'hae, v);
            $display("  %0s: stream length %0d bytes; ample credit -> 0xae %04h, cur %06h", name, L, v, cur_pos);
            if (L < 8) begin $display("FAIL: %0s phase 0 streamed %0d bytes", name, L); errors = errors + 1; end
            wr(8'hae, 16'ha000);                                       // the game's stop
            repeat (20) @(negedge clk);
            // ---- phase 1: exact reports, as the HPS sends them ----
            last_sent = hps_cons;
            setup; @(negedge clk);
            hps_cons = last_sent + 16'd1;                              // re-arm: last sent + 1
            repeat (30) @(negedge clk);                                // a poll later
            burst;                                                     // ~133 ms later in the game
            repeat (30) @(negedge clk);
            played = 0;
            for (k = 0; k < 40 && played < L; k = k + 1) begin
                played = played + 7; if (played > L) played = L;
                hps_cons = last_sent + 16'd1 + played[15:0];
                repeat (40) @(negedge clk);
            end
            repeat (200) @(negedge clk);
            rd(8'hae, v);
            $display("  %0s: exact reports up to %0d -> 0xae %04h, cur %06h", name, played, v, cur_pos);
            if (v[12] !== 1'b0) begin
                $display("FAIL: %0s: 0xae bit 12 still set after the HPS reported the whole stream (the preview would play once)", name);
                errors = errors + 1;
            end
        end
    endtask

    initial begin
        run_model(1'b0, "MAME");
        run_model(1'b1, "bemani");
        if (errors == 0) $display("RESULT: PASS (s573_mp3_rearm)");
        else             $display("RESULT: FAIL (s573_mp3_rearm, %0d errors)", errors);
        $finish;
    end
endmodule
