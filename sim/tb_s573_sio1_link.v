// tb_s573_sio1_link.v - the SIO1 cable's far end (rtl/s573_sio1_link.v)
//   * TX bytes from SIO1 queue up and come out in order over CMD_573_SIO1, with
//     the count in word0 and valid=0 once empty
//   * nothing reaches SIO1's receiver until the HPS attaches; then bytes go down
//     in order, one per rx_take
//   * detach empties the down FIFO; overflow of either FIFO is sticky and cleared
//     by word1 clr_ovf
//   * word1 bit 15 carries the core's pause (SIO1_MUT_NO_PAUSED: RED)
`timescale 1ns/1ps
module tb_s573_sio1_link;
    reg clk = 0; always #15 clk = ~clk;
    reg rst = 1;
    reg tx_stb = 0; reg [7:0] tx_byte = 0;
    wire rx_valid; wire [7:0] rx_byte; reg rx_take = 0;
    reg stb = 0; reg [9:0] idx = 0; reg [15:0] din = 0; wire [15:0] dout;
    wire attached;
    reg paused = 0;
    integer errors = 0, i;
    reg [15:0] w;

    s573_sio1_link dut(.clk(clk), .rst(rst), .tx_stb(tx_stb), .tx_byte(tx_byte),
        .rx_valid(rx_valid), .rx_byte(rx_byte), .rx_take(rx_take), .dtr(1'b1), .rts(1'b0),
        .stb(stb), .idx(idx), .din(din), .dout(dout), .paused(paused), .attached(attached));

    task check(input c, input [8*64-1:0] m);
        begin if (c) $display("  ok: %0s", m); else begin $display("FAIL: %0s", m); errors = errors + 1; end end
    endtask
    // one SPI word: dout sampled at the strobe, then a gap like the real SPI
    task word(input [9:0] k, input [15:0] d, output [15:0] r);
        begin
            @(posedge clk); idx <= k; din <= d; #1;
            r = dout; stb <= 1;
            @(posedge clk); stb <= 0;
            repeat (20) @(posedge clk);
        end
    endtask
    task send_tx(input [7:0] b);
        begin @(posedge clk); tx_stb <= 1; tx_byte <= b; @(posedge clk); tx_stb <= 0; end
    endtask

    initial begin
        repeat (4) @(posedge clk); rst <= 0; repeat (4) @(posedge clk);
        // ---- up direction
        for (i = 0; i < 5; i = i + 1) send_tx(8'hc0 + i);
        repeat (5) @(posedge clk);
        word(0, 16'h0066, w);
        $display("word0 = %h", w);
        check(w[15] == 1 && w[14] == 0 && w[13] == 1 && w[9:0] == 5, "word0: presence, detached, dtr, 5 bytes up");
        word(1, 16'h0000, w);
        check(w[10:0] == 1024, "word1: down FIFO all free");
        for (i = 0; i < 6; i = i + 1) begin
            word(2 + i, 16'h0000, w);
            if (i < 5) check(w[15] && w[7:0] == 8'hc0 + i, "up byte in order");
            else       check(!w[15], "valid=0 once empty");
        end
        // ---- down direction, detached: dropped
        word(0, 16'h0066, w);
        word(1, 16'h0000, w);
        word(2, 16'h8041, w);
        repeat (5) @(posedge clk);
        check(!rx_valid, "detached: nothing reaches SIO1");
        // ---- attach, push 3
        word(0, 16'h0066, w);
        word(1, 16'h8001, w);
        word(2, 16'h8011, w); word(3, 16'h8022, w); word(4, 16'h0099, w); word(5, 16'h8033, w);
        check(attached, "attached");
        repeat (3) @(posedge clk);
        for (i = 0; i < 3; i = i + 1) begin
            check(rx_valid && rx_byte == (8'h11 * (i + 1)), "down byte in order (invalid word skipped)");
            @(posedge clk); rx_take <= 1; @(posedge clk); rx_take <= 0; repeat (3) @(posedge clk);
        end
        check(!rx_valid, "down FIFO empty");
        // ---- detach flushes
        word(0, 16'h0066, w); word(1, 16'h8001, w); word(2, 16'h80aa, w); word(3, 16'h80bb, w);
        word(0, 16'h0066, w); word(1, 16'h8000, w);
        repeat (3) @(posedge clk);
        check(!attached && !rx_valid, "detach: unplugged and the down FIFO emptied");
        // ---- up overflow
        for (i = 0; i < 1030; i = i + 1) send_tx(i[7:0]);
        word(0, 16'h0066, w);
        check(w[11] == 1 && w[9:0] == 10'h3ff, "up overflow: sticky flag, count saturates");
        word(1, 16'h8002, w);
        word(0, 16'h0066, w);
        check(w[11] == 0, "clr_ovf clears it");
        // word 1 bit 15: the core's pause, for the unit stand-in's clock (2026-12-21)
        paused = 0;
        word(10'd0, 16'h0000, w); word(10'd1, 16'h0000, w);
        check(w[15] == 1'b0, "word1 bit 15 = 0 while running");
        paused = 1;
        word(10'd0, 16'h0000, w); word(10'd1, 16'h0000, w);
        check(w[15] == 1'b1, "word1 bit 15 = 1 while the core is paused");
        check(w[10:0] <= 11'd1024, "word1 still carries dn_free");
        paused = 0;
        if (errors == 0) $display("RESULT: PASS (s573_sio1_link)"); else $display("RESULT: FAIL (s573_sio1_link, %0d)", errors);
        $finish;
    end
endmodule
