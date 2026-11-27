// tb_s573_snac_map.v -- the PS1 pad -> joy bit map (rtl/s573_snac_map.v), row by
// row against the table agreed 2026-11-27 (see the module header): every single
// pad button on both ports in all four control profiles, plus Left+Right at once
// (a mat allows it, psx-spx "Dance Mats").
// RED: `make SNAC_MAP_NAIVE=1 s573_snac_map` -- one map for every game and port.
`timescale 1ns/1ps
module tb_s573_snac_map;
    reg  [1:0]  profile;
    reg  [15:0] b1, b2;
    wire [11:0] j1, j2;
    s573_snac_map dut (.profile(profile), .btn1(b1), .btn2(b2), .joy1(j1), .joy2(j2));

    // joy bits
    localparam R = 0, L = 1, D = 2, U = 3, UL = 4, SL = 5, SR = 6, UR = 7, COIN = 8, START = 9;
    integer fails = 0, checks = 0;

    // the agreed table: which joy bit one pad button gives (-1 = none)
    function integer want(input integer pbit, input integer prof, input integer port);
        begin
            want = -1;
            if (prof == 2 || prof == 3) want = -1;          // DrumMania / Guitar Freaks
            else if (prof == 1 && port == 2) want = -1;     // Solo: one player
            else case (pbit)
                0:  want = COIN;                             // Select
                3:  want = START;                            // Start
                4:  want = U;  5: want = R;  6: want = D;  7: want = L;
                12: want = SL;                               // Triangle
                15: want = SR;                               // Square
                13: want = (prof == 1) ? UR : START;         // Circle
                14: want = (prof == 1) ? UL : -1;            // Cross
                default: want = -1;                          // L1/L2/R1/R2/L3/R3
            endcase
        end
    endfunction

    integer prof, port, pb, w;
    reg [11:0] got, exp;
    initial begin
        for (prof = 0; prof < 4; prof = prof + 1)
            for (port = 1; port <= 2; port = port + 1)
                for (pb = 0; pb < 16; pb = pb + 1) begin
                    profile = prof;
                    b1 = (port == 1) ? (16'd1 << pb) : 16'd0;
                    b2 = (port == 2) ? (16'd1 << pb) : 16'd0;
                    #1;
                    w = want(pb, prof, port);
                    exp = (w < 0) ? 12'd0 : (12'd1 << w);
                    got = (port == 1) ? j1 : j2;
                    checks = checks + 1;
                    if (got !== exp || ((port == 1) ? j2 : j1) !== 12'd0) begin
                        fails = fails + 1;
                        $display("FAIL profile %0d port %0d pad bit %0d: joy %b, want %b", prof, port, pb, got, exp);
                    end
                end
        // Left + Right together, standard DDR, port 1
        profile = 0; b1 = 16'h00a0; b2 = 0; #1;
        checks = checks + 1;
        if (j1 !== ((12'd1 << L) | (12'd1 << R))) begin fails = fails + 1; $display("FAIL Left+Right: %b", j1); end
        if (fails) $display("RESULT: FAIL (s573_snac_map, %0d of %0d checks)", fails, checks);
        else       $display("RESULT: PASS (s573_snac_map, %0d checks)", checks);
        $finish;
    end
endmodule
