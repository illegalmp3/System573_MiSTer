// tb_s573_npu_replay.v - rtl/s573_npu.v against the model the HPS stand-in was
// tested with (support/s573/tests/test_s573_npu.c): that test records every access
// of a full bring-up -- the game's register reads and writes and the HPS's
// CMD_573_NPU words -- with the value its model of this module returned
// (NPU_TRACE=file). Here the same accesses are replayed, in the same order, on
// the RTL, and every read and every word must return the same value. So the stand-in's
// GREEN run (board ID, reset, handshake, link test, upload, run, first ping,
// identity, a ping and a socket call, then a second bring-up) holds for the RTL too.
//   trace lines:  W off val  |  R off val  |  X idx din dout  |  E
// make -C sim s573_npu_replay builds the host test and writes the trace first.
`timescale 1ns/1ps
module tb_s573_npu_replay;
    reg clk = 0; always #15 clk = ~clk;
    reg rst = 1;
    reg sel = 0, we = 0, re = 0; reg [5:0] off = 0; reg [15:0] wdata = 0;
    wire [15:0] rdata;
    reg stb = 0; reg [9:0] idx = 0; reg [15:0] din = 0; wire [15:0] dout;
    wire attached;
    integer fd, n, errors = 0, lines = 0, reads = 0, words = 0;
    reg [8*2-1:0] kind;
    integer a, b, c;
    reg [15:0] got;
    reg [8*256-1:0] path;

    s573_npu dut(.clk(clk), .rst(rst), .sel(sel), .we(we), .re(re), .off(off),
        .wdata(wdata), .rdata(rdata), .stb(stb), .idx(idx), .din(din), .dout(dout),
        .attached(attached));

    initial begin
        if (!$value$plusargs("trace=%s", path)) path = "build/npu.trace";
        fd = $fopen(path, "r");
        if (fd == 0) begin $display("RESULT: FAIL (no trace %0s)", path); $finish; end
        repeat (4) @(posedge clk); rst <= 0; repeat (4) @(posedge clk);
        while (!$feof(fd)) begin
            n = $fscanf(fd, "%s", kind);
            if (n != 1) begin end
            else if (kind[7:0] == "E") begin
                $fclose(fd);
                $display("replayed %0d lines: %0d reads, %0d HPS words, %0d mismatches", lines, reads, words, errors);
                if (errors == 0) $display("RESULT: PASS tb_s573_npu_replay");
                else             $display("RESULT: FAIL tb_s573_npu_replay (%0d)", errors);
                $finish;
            end else if (kind[7:0] == "W") begin
                n = $fscanf(fd, "%h %h", a, b);
                @(posedge clk); sel <= 1; we <= 1; off <= a; wdata <= b;
                @(posedge clk); sel <= 0; we <= 0;
                repeat (3) @(posedge clk);
                lines = lines + 1;
            end else if (kind[7:0] == "R") begin
                n = $fscanf(fd, "%h %h", a, b);
                @(posedge clk); sel <= 1; re <= 1; off <= a;
                @(posedge clk); @(posedge clk); #1 got = rdata;
                @(posedge clk); sel <= 0; re <= 0;
                repeat (3) @(posedge clk);
                if (got !== b[15:0]) begin
                    errors = errors + 1;
                    if (errors < 20) $display("MISMATCH line %0d: read %02h -> rtl %04h, model %04h", lines + 1, a, got, b[15:0]);
                end
                lines = lines + 1; reads = reads + 1;
            end else if (kind[7:0] == "X") begin
                n = $fscanf(fd, "%h %h %h", a, b, c);
                @(posedge clk); idx <= a; din <= b; #1;
                got = dout; stb <= 1;
                @(posedge clk); stb <= 0;
                repeat (2) @(posedge clk);
                if (got !== c[15:0]) begin
                    errors = errors + 1;
                    if (errors < 20) $display("MISMATCH line %0d: word %0d din %04h -> rtl %04h, model %04h", lines + 1, a, b[15:0], got, c[15:0]);
                end
                lines = lines + 1; words = words + 1;
            end
        end
        $display("RESULT: FAIL (trace ended without E)");
        $finish;
    end
endmodule
