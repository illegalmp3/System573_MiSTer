// tb_s573_npu.v - the e-Amusement network unit's slot-2 window (rtl/s573_npu.v)
//   * detached: the window reads 0xffff (empty slot), word0 still shows presence
//   * attached: board ID 5, magic, status, scratch loopback with the game's own 11
//     patterns (0x8001b504), control writes counted for the HPS, reset counted
//   * the game's write transfer (0x30 = n, n words to 0x20, 0x30 back to 0) comes
//     out to the HPS in order, and each word the HPS takes moves the unit's RX
//     pointer (read at 0x36) by 2
//   * words the HPS pushes stay invisible to the game's pointer arithmetic until the
//     commit: rd(0x34) does not move before it (RED under S573_NPU_MUT_COMMIT_PER_WORD)
//   * the game's read transfer (0x30 = 0x8000|n, words from 0x20) pops exactly one
//     word per access although the read strobe lasts 3 cycles (RED under
//     S573_NPU_MUT_POP_EACH_CYCLE); 0x32 counts down to 0
//   * a unit reset (0x04 <- 0) clears status/magic at once, and voids a transaction
//     racing it (RED under S573_NPU_MUT_RESET_NOVOID)
//   * zero_ptrs and flush
`timescale 1ns/1ps
module tb_s573_npu;
    reg clk = 0; always #15 clk = ~clk;
    reg rst = 1;
    reg sel = 0, we = 0, re = 0; reg [5:0] off = 0; reg [15:0] wdata = 0;
    wire [15:0] rdata;
    reg stb = 0; reg [9:0] idx = 0; reg [15:0] din = 0; wire [15:0] dout;
    wire attached;
    integer errors = 0, i;
    reg [15:0] w, r, p0, p1;
    reg [15:0] pat [0:10];

    s573_npu dut(.clk(clk), .rst(rst), .sel(sel), .we(we), .re(re), .off(off),
        .wdata(wdata), .rdata(rdata), .stb(stb), .idx(idx), .din(din), .dout(dout),
        .attached(attached));

    task check(input c, input [8*72-1:0] m);
        begin if (c) $display("  ok: %0s", m); else begin $display("FAIL: %0s", m); errors = errors + 1; end end
    endtask
    // the 573: a one-cycle write; a read whose strobe lasts 3 cycles, the data
    // latched while it is high (system573_top's exp1_rdata), then a bus gap
    task bwr(input [5:0] o, input [15:0] d);
        begin
            @(posedge clk); sel <= 1; we <= 1; off <= o; wdata <= d;
            @(posedge clk); sel <= 0; we <= 0;
            repeat (3) @(posedge clk);
        end
    endtask
    task brd(input [5:0] o, output [15:0] d);
        begin
            @(posedge clk); sel <= 1; re <= 1; off <= o;
            @(posedge clk); @(posedge clk); #1 d = rdata;
            @(posedge clk); sel <= 0; re <= 0;
            repeat (3) @(posedge clk);
        end
    endtask
    // one SPI word: dout sampled at the strobe, then a gap like the real SPI
    task word(input [9:0] k, input [15:0] d, output [15:0] rr);
        begin
            @(posedge clk); idx <= k; din <= d; #1;
            rr = dout; stb <= 1;
            @(posedge clk); stb <= 0;
            repeat (8) @(posedge clk);
        end
    endtask
    // a transaction header: cmd, word1 flags, ptr words, P, Q
    task hdr(input [15:0] f, input [15:0] ptx, input [15:0] prx, input [9:0] np, input [9:0] nq);
        begin
            word(0, 16'h0065, w);
            word(1, f, w);
            word(2, ptx, w);
            word(3, prx, w);
            word(4, {6'd0, np}, w);
            word(5, {6'd0, nq}, w);
        end
    endtask

    initial begin
        pat[0]=16'hffff; pat[1]=16'hff00; pat[2]=16'h00ff; pat[3]=16'hf0f0; pat[4]=16'h0f0f;
        pat[5]=16'hcccc; pat[6]=16'h3333; pat[7]=16'haaaa; pat[8]=16'h5555; pat[9]=16'h1248; pat[10]=16'h0000;
        repeat (4) @(posedge clk); rst <= 0; repeat (4) @(posedge clk);

        // ---- detached
        brd(6'h3a, r); check(r == 16'hffff, "detached: magic reads 0xffff (empty slot)");
        brd(6'h06, r); check(r == 16'hffff, "detached: board ID reads 0xffff");
        word(0, 16'h0065, w); check(w[15] == 1 && w[14] == 0, "word0: presence, detached");

        // ---- attach: magic on, status 5
        hdr(16'h8000 | 16'h4000 | 16'h2000 | 16'h0005, 0, 0, 0, 0);
        brd(6'h06, r); check(r[3:0] == 4'h5, "attached: board ID nibble 5");
        brd(6'h3a, r); check(r == 16'h5963, "attached: magic 0x5963");
        brd(6'h02, r); check(r[3:0] == 4'h5, "status nibble from the HPS");

        // ---- control writes + reset
        bwr(6'h04, 16'h0000); bwr(6'h00, 16'h0000); bwr(6'h04, 16'h0001); bwr(6'h00, 16'h0003);
        word(0, 16'h0065, w);
        check(w[13] == 1 && w[11:8] == 4'h3 && w[7:4] == 4'd2 && w[3:0] == 4'd1,
              "word0: reg04=1, ctl=3, 2 control writes, 1 reset");
        brd(6'h02, r); check(r[3:0] == 4'h0, "the unit reset cleared the status at once");
        brd(6'h3a, r); check(r == 16'h0000, "the unit reset cleared the magic");
        // a transaction racing a reset: word0 read, then the 573 resets the unit,
        // then word1 arrives with the old state -- it must not be applied
        word(0, 16'h0065, w);
        bwr(6'h04, 16'h0000); bwr(6'h04, 16'h0001);
        word(1, 16'h8000 | 16'h4000 | 16'h2000 | 16'h000f, w);
        word(2, 0, w); word(3, 0, w); word(4, 0, w); word(5, 0, w);
        check(w[4] == 1, "word5: reset_in_txn");
        brd(6'h02, r); check(r[3:0] == 4'h0, "a word1 racing a unit reset is void (status stays 0)");
        hdr(16'h8000 | 16'h4000 | 16'h2000 | 16'h0005, 0, 0, 0, 0);

        // ---- scratch loopback, the game's patterns
        r = 0;
        for (i = 0; i < 11; i = i + 1) begin
            bwr(6'h3c, pat[i]); brd(6'h3c, p0);
            if (p0 != pat[i]) r = r + 1;
        end
        check(r == 0, "scratch 0x3c reads back all 11 link-test patterns");

        // ---- the game's write transfer: 5 words
        brd(6'h24, p0);
        bwr(6'h30, 16'h0005);
        brd(6'h30, r); check(r == 5, "0x30: write transfer of 5 pending");
        for (i = 0; i < 5; i = i + 1) bwr(6'h20, 16'ha000 + i);
        brd(6'h30, r); check(r == 0, "0x30: back to 0 after the 5 words");
        brd(6'h24, p1); check(p0 - p1 == 5, "0x24: free space down by 5");
        bwr(6'h34, 16'h000a);                        // the game's doorbell: its TX pointer
        brd(6'h36, p0);
        word(0, 16'h0065, w);
        word(1, 16'h0000, w); check(w == 5, "word1: 5 words for the HPS");
        word(2, 0, w); check(w == 16'h000a, "word2: the game's TX pointer");
        word(3, 0, w); word(4, 16'd5, w); word(5, 16'd0, w);
        r = 0;
        for (i = 0; i < 5; i = i + 1) begin word(6 + i, 0, w); if (w != 16'ha000 + i) r = r + 1; end
        check(r == 0, "the 5 words reach the HPS in order");
        brd(6'h36, p1); check(p1 - p0 == 10, "unit RX pointer (0x36) moved by 10 bytes");

        // ---- push 4 words, then commit
        brd(6'h34, p0);
        hdr(16'h0000, 0, 0, 0, 4);
        for (i = 0; i < 4; i = i + 1) word(6 + i, 16'hb000 + i, w);
        brd(6'h34, p1); check(p1 == p0, "pushed but not committed: unit TX pointer (0x34) unchanged");
        brd(6'h26, r);  check(r == 4, "0x26: 4 words in the FIFO");
        hdr(16'h8000 | 16'h4000 | 16'h2000 | 16'h0200 | 16'h0005, 0, 0, 0, 0);
        brd(6'h34, p1); check(p1 - p0 == 8, "commit: unit TX pointer moves by 8 bytes");

        // ---- the game's read transfer of those 4 words
        bwr(6'h30, 16'h8004);
        brd(6'h32, r); check(r == 4, "0x32: read transfer of 4 pending");
        r = 0;
        for (i = 0; i < 4; i = i + 1) begin brd(6'h20, w); if (w != 16'hb000 + i) r = r + 1; end
        check(r == 0, "one word per read access, in order (3-cycle strobes)");
        brd(6'h26, w); check(w == 0, "0x26: FIFO empty");
        brd(6'h32, w); check(w == 0, "0x32: back to 0");

        // ---- zero_ptrs and flush: the unit's half of a ring reset, with a new status
        hdr(16'h8000 | 16'h4000 | 16'h2000 | 16'h1800 | 16'h0400 | 16'h0001, 0, 0, 0, 0);
        brd(6'h34, r); check(r == 16'h0000, "zero_ptrs: unit TX pointer 0");
        brd(6'h36, r); check(r == 16'h0000, "zero_ptrs: unit RX pointer 0");
        brd(6'h02, r); check(r[3:0] == 4'h1, "status 1 with the ring reset");
        // detach: empty slot again
        hdr(16'h8000, 0, 0, 0, 0);
        brd(6'h3a, r); check(r == 16'hffff, "detached again: 0xffff");

        if (errors == 0) $display("RESULT: PASS tb_s573_npu");
        else             $display("RESULT: FAIL tb_s573_npu (%0d)", errors);
        $finish;
    end
endmodule
