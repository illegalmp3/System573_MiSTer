`timescale 1ns/1ps
// tb_s573_dio_trace.v -- the DIO event recorder (rtl/s573_dio_trace.v) on a real
// k573dio with the 573 MP3 Board option at MAME (bemani) (model B), through a
// scripted preview: setup writes, stream start, 0xcc write, frame sync and counter
// release, the stream reaching its end (has_ended, END), an end rewrite while ended
// (the preview-loop case), and the stop; the first sample at the DAC (AUD). Checks what is kept, what is not, the
// window, change-only status reads (kept outside the window too), the internal
// events and the entry layout the firmware decodes. Phase A repeats a short part
// with the option at MAME and checks the model bit.
//
// RED/GREEN: `make DIOTRACE_RED=1 s573_dio_trace` builds it with no recorder (the
// read-out tied to 0, as in a build without S573_DIO_TRACE); it must FAIL.
module tb_s573_dio_trace;
    reg        clk = 0, rst = 1;
    reg        sel = 0, we = 0, re = 0;
    reg [7:0]  off = 0;
    reg [15:0] din = 0;
    reg        model_b = 1'b1;
    reg        out_ready = 1'b0;
    reg        fsync = 0, fidle = 0, tick = 0;
    wire [15:0] dout;
    wire [15:0] fctl;
    wire [3:0]  t_state;
    wire        t_fsync;
    wire [15:0] t_frames, t_cnt;
    wire        t_aud;
    reg  [9:0]  rd_addr = 0;
    wire [15:0] rd_data, count;
    integer errors = 0;

    k573dio #(.RAM_WORDS(4096), .DS_CLK_HZ(1_000_000)) dio (
        .clk(clk), .rst(rst), .sel(sel), .off(off), .we(we), .re(re),
        .din(din), .dout(dout), .lamp(),
        .dio_wait(), .dac_en(), .cfg_ddrsbm(1'b0), .chart_ofs_ms(5'd0), .mp3_model_b(model_b),
        .mem_rd_req(), .mem_rd_addr(), .mem_rd_q(64'd0), .mem_rd_ack(1'b0),
        .mem_wr_req(), .mem_wr_addr(), .mem_wr_data(), .mem_wr_ack(1'b0),
        .dbg_wfifo_ovf(), .dbg_dio_hi_write(), .dbg_wfifo_state(), .dbg_ram_adr(),
        .crypto_key1(), .crypto_key2(), .crypto_key3(), .mp3_start(), .mp3_end(),
        .fpga_ctrl(fctl), .network_id(), .cfg_epoch(), .gain_ll(), .gain_rr(), .gain_stb(),
        .mp3_cur_pos(), .mp3_out_ready(out_ready), .mp3_out_byte(), .mp3_out_valid(),
        .dec_frame_sync(fsync), .dec_frame_idle(fidle), .pcm_sample_tick(tick),
        .mp3_mute_b(), .cfg_b8(),
        .trc_state(t_state), .trc_fsync(t_fsync), .trc_frames(t_frames), .trc_cnt(t_cnt), .trc_aud(t_aud)
    );
`ifdef DIOTRACE_RED
    assign rd_data = 16'd0;
    assign count   = 16'd0;
`else
    // 1 clock = 1 us, window 2000 us
    s573_dio_trace #(.CLK_HZ(1_000_000), .WINDOW_US(2000)) dut (
        .clk(clk), .rst(rst), .sel(sel), .off(off), .we(we), .re(re), .din(din), .dout(dout),
        .state(t_state), .fsync(t_fsync), .frames(t_frames), .cnt_lo(t_cnt), .aud(t_aud), .fpga_ctrl(fctl),
        .rd_addr(rd_addr), .rd_data(rd_data), .count(count)
    );
`endif
    always #5 clk = ~clk;

    task wr(input [7:0] a, input [15:0] d);
        begin @(negedge clk); sel=1; we=1; off=a; din=d; @(negedge clk); sel=0; we=0; end
    endtask
    // a read held 3 cycles, as the EXP1 slave holds re
    task rd(input [7:0] a);
        begin @(negedge clk); sel=1; re=1; off=a; @(negedge clk); @(negedge clk); @(negedge clk); sel=0; re=0; @(negedge clk); end
    endtask
    task ticks(input integer n); integer i; begin
        for (i=0;i<n;i=i+1) begin @(negedge clk); tick=1; @(negedge clk); tick=0; end end
    endtask
    task sync1; begin @(negedge clk); fsync=1; @(negedge clk); fsync=0; end endtask
    task configure; integer i; reg [63:0] bits; begin
        wr(8'hf6, 16'h8000); wr(8'hf6, 16'hc000); wr(8'hf6, 16'hf000);
        repeat (100) @(negedge clk);
        bits = {8'hff, 4'b0010, 24'd64, 28'hfffffff};
        for (i = 63; i >= 0; i = i - 1) wr(8'hf8, {bits[i], 15'd0});
    end endtask

    // ---- read entry i back through the 4-word port ----
    reg [63:0] e;
    task get(input integer i); integer w; begin
        for (w = 0; w < 4; w = w + 1) begin
            @(negedge clk); rd_addr = {i[7:0], w[1:0]};
            @(negedge clk); @(negedge clk);
            e[w*16 +: 16] = rd_data;
        end
    end endtask

    // ---- the expected sequence ----
    integer n_exp = 0;
    reg [7:0]  x_off  [0:63];
    reg [3:0]  x_kind [0:63];
    reg [15:0] x_data [0:63];
    reg        x_dchk [0:63];
    reg        x_mb   [0:63];
    task expect_ev(input [3:0] k, input [7:0] o, input [15:0] d, input dchk); begin
        x_kind[n_exp] = k; x_off[n_exp] = o; x_data[n_exp] = d; x_dchk[n_exp] = dchk;
        x_mb[n_exp] = model_b; n_exp = n_exp + 1;
    end endtask

    integer i, i_held, i_rel, i_gap;
    reg [31:0] t_prev;
    initial begin
        repeat (4) @(posedge clk); rst = 0; repeat (2) @(posedge clk);
        configure;                     // 0xf6 / 0xf8: not kept

        // ---- outside a window: kept writes, not-kept writes, change-only status reads ----
        wr(8'he8, 16'h2000);           expect_ev(0, 8'he8, 16'h2000, 1);   // SOI on (B1g)
        wr(8'he0, 16'h1234);           // lamp: not kept
        wr(8'hb4, 16'h0001);           // DRAM data: not kept
        wr(8'hee, 16'h0001);           // DS2401: not kept
        wr(8'hac, 16'h0003);           // MAS I2C: not kept
        rd(8'haa); rd(8'haa);          expect_ev(1, 8'haa, 16'ha000, 1);   // once, outside a window
        rd(8'hcc);                     // counter read outside a window: not kept

        // ---- preview start: start/end writes open the window ----
        wr(8'ha0, 16'h0000);           expect_ev(0, 8'ha0, 16'h0000, 1);
        wr(8'ha2, 16'h0100);           expect_ev(0, 8'ha2, 16'h0100, 1);
        wr(8'ha4, 16'h0000);           expect_ev(0, 8'ha4, 16'h0000, 1);
        wr(8'ha6, 16'h0110);           expect_ev(0, 8'ha6, 16'h0110, 1);   // 16-byte window
        wr(8'hae, 16'he000);           expect_ev(0, 8'hae, 16'he000, 1);
                                       expect_ev(4, 8'h00, 16'he000, 1);   // streaming (bit 12) up
        rd(8'hae); rd(8'hae);          expect_ev(1, 8'hae, 16'h1000, 1);   // once (B9: bit 12 only)
        wr(8'hcc, 16'h0000);           expect_ev(0, 8'hcc, 16'h0000, 1);   // counter held until a frame
        rd(8'hcc);                     expect_ev(1, 8'hcc, 16'h0000, 1);   // every counter read in the window
        i_held = n_exp - 1;
        ticks(5);                      expect_ev(7, 8'h00, 16'h0000, 1);   // AUD: first sample, counter held at 0 (once)
        sync1;                         expect_ev(2, 8'h00, 16'h0001, 1);   // frame sync, 0xa8 = 1
                                       expect_ev(3, 8'h00, 16'h0000, 1);   // counter released at 0
        i_rel = n_exp - 1;
        ticks(10);
        rd(8'hcc);                     expect_ev(1, 8'hcc, 16'd10, 1);
        rd(8'ha8);                     expect_ev(1, 8'ha8, 16'h0001, 1);
        rd(8'ha8);                     // unchanged: not kept

        // ---- the window's 16 bytes go out: has_ended, streaming down ----
        out_ready = 1'b1;
        repeat (200) @(negedge clk);
        out_ready = 1'b0;
                                       expect_ev(5, 8'h00, 16'he000, 1);   // streaming down
                                       expect_ev(6, 8'h00, 16'd10, 1);     // END (has_ended) at counter 10
        rd(8'hae);                     expect_ev(1, 8'hae, 16'h0000, 1);   // bit 12 low: ended
        // the preview-loop case: the end rewritten to the same value while ended
        wr(8'ha4, 16'h0000);           expect_ev(0, 8'ha4, 16'h0000, 1);
        wr(8'ha6, 16'h0110);           expect_ev(0, 8'ha6, 16'h0110, 1);
        rd(8'hae);                     // unchanged: not kept (B7: an end write does not re-arm)

        // ---- after the window: counter reads and frame syncs are not kept ----
        repeat (2100) @(negedge clk);
        i_gap = n_exp;
        rd(8'hcc);
        sync1;
        rd(8'ha8);                     // changed (2), but outside a window: not kept
        rd(8'haa);                     expect_ev(1, 8'haa, 16'hc000, 1);   // changed (PLAYING): kept outside
        wr(8'hae, 16'h0000);           expect_ev(0, 8'hae, 16'h0000, 1);
        repeat (4) @(negedge clk);

        if (count !== n_exp[15:0]) begin
            $display("FAIL: %0d entries recorded, expected %0d", count, n_exp); errors = errors + 1;
        end
        // ---- compare (B) ----
        for (i = 0; i < n_exp; i = i + 1) begin
            get(i);
            if (e[23:20] !== x_kind[i] || e[31:24] !== x_off[i] || (x_dchk[i] && e[15:0] !== x_data[i])) begin
                $display("FAIL: entry %0d = kind %0d off %02h data %04h (expected kind %0d off %02h data %04h)",
                         i, e[23:20], e[31:24], e[15:0], x_kind[i], x_off[i], x_data[i]);
                errors = errors + 1;
            end else
                $display("  ok  entry %2d t=%0d kind %0d off %02h data %04h state %b",
                         i, e[63:32], e[23:20], e[31:24], e[15:0], e[19:16]);
            if (i > 0 && e[63:32] < t_prev) begin
                $display("FAIL: entry %0d time %0d goes back from %0d", i, e[63:32], t_prev); errors = errors + 1;
            end
            if (e[19] !== x_mb[i]) begin
                $display("FAIL: entry %0d state %b: model bit != %b", i, e[19:16], x_mb[i]); errors = errors + 1;
            end
            t_prev = e[63:32];
        end
        get(i_held); if (e[18] !== 1'b1) begin $display("FAIL: held bit not set while held"); errors = errors + 1; end
        get(i_rel + 1); if (e[18] !== 1'b0) begin $display("FAIL: held bit still set after the release"); errors = errors + 1; end
        get(i_held); if (e[17] !== 1'b1) begin $display("FAIL: streaming bit not set while streaming"); errors = errors + 1; end
        get(i_rel + 4); if (e[16] !== 1'b1) begin $display("FAIL: has_ended bit not set in the entry after END"); errors = errors + 1; end
        get(i_gap); t_prev = e[63:32]; get(i_gap - 1);
        if (t_prev - e[63:32] < 2000) begin
            $display("FAIL: time between entries %0d and %0d is %0d us (expected >= 2000)", i_gap-1, i_gap, t_prev - e[63:32]);
            errors = errors + 1;
        end

        // ---- phase A: the model bit, and kept writes ----
        rst = 1; model_b = 1'b0; repeat (4) @(negedge clk); rst = 0; @(negedge clk);
        if (count !== 16'd0) begin $display("FAIL: count %0d after reset", count); errors = errors + 1; end
        n_exp = 0;
        configure;
        wr(8'he8, 16'h2000);           expect_ev(0, 8'he8, 16'h2000, 1);
        wr(8'ha0, 16'h0000);           expect_ev(0, 8'ha0, 16'h0000, 1);
        repeat (4) @(negedge clk);
        if (count !== n_exp[15:0]) begin
            $display("FAIL: phase A: %0d entries recorded, expected %0d", count, n_exp); errors = errors + 1;
        end
        for (i = 0; i < n_exp; i = i + 1) begin
            get(i);
            if (e[23:20] !== x_kind[i] || e[31:24] !== x_off[i] || e[15:0] !== x_data[i] || e[19] !== 1'b0) begin
                $display("FAIL: A entry %0d = kind %0d off %02h data %04h state %b", i, e[23:20], e[31:24], e[15:0], e[19:16]);
                errors = errors + 1;
            end
        end

        if (errors == 0) $display("RESULT: PASS (s573_dio_trace)");
        else             $display("RESULT: FAIL (s573_dio_trace, %0d errors)", errors);
        $finish;
    end
endmodule
