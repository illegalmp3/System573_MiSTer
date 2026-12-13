// tb_s573_snac_map.v -- the PS1 pad -> joy bit map (rtl/s573_snac_map.v), row by
// row against the table agreed 2026-11-27 (see the module header): every single
// pad button on both ports in all four control profiles, plus Left+Right at once
// (a mat allows it, psx-spx "Dance Mats").
// Guitar Freaks (2026-12-13): the rows read from Konami's PS1 Guitar Freaks
// controller (session 24), and that log's own button words replayed -- at rest
// (Left + Right held) the guitar must press nothing, or it would turn the Effect Knob.
// DrumMania (2026-12-13): the rows read from a Konami drum controller (session 30),
// and that log's button words replayed: at rest (Up + Left + Right held) nothing, and
// port 2 never (one player).
// RED: `make SNAC_MAP_NAIVE=1 s573_snac_map` -- one map for every game and port;
//      `make SNAC_MAP_NO_GF=1 s573_snac_map` -- the map before Guitar Freaks;
//      `make SNAC_MAP_NO_DM=1 s573_snac_map` -- the map before DrumMania.
`timescale 1ns/1ps
module tb_s573_snac_map;
    reg  [1:0]  profile;
    reg  [15:0] b1, b2;
    wire [11:0] j1, j2;
    s573_snac_map dut (.profile(profile), .btn1(b1), .btn2(b2), .joy1(j1), .joy2(j2));

    // joy bits
    localparam R = 0, L = 1, D = 2, U = 3, UL = 4, SL = 5, SR = 6, UR = 7, COIN = 8, START = 9;
    // the Guitar Freaks profile's roles on the same joy bits (emu.sv p1_gf / p2_gf)
    localparam GF_PICK_U = 3, GF_PICK_D = 2, GF_R = 4, GF_G = 5, GF_B = 6, GF_WAIL = 7;
    // the DrumMania profile's roles (emu.sv p1_ctrl standard order, MAME drmn)
    localparam DM_LTOM = 0, DM_HTOM = 1, DM_SNARE = 2, DM_HIHAT = 3, DM_CYM = 4, DM_BASS = 6;
    integer fails = 0, checks = 0;

    // the agreed table: which joy bit one pad button gives (-1 = none)
    function integer want(input integer pbit, input integer prof, input integer port);
        begin
            want = -1;
            if (prof == 2 && port == 2) want = -1;          // DrumMania: one player
            else if (prof == 2) case (pbit)                 // DrumMania, port 1
                0:  want = COIN;                             // Select
                3:  want = START;                            // Start
                12: want = DM_HIHAT;                         // Triangle
                13: want = DM_SNARE;                         // Circle
                9:  want = DM_HTOM;                          // R2
                11: want = DM_LTOM;                          // R1
                14: want = DM_CYM;                           // Cross
                8:  want = DM_BASS;                          // L2
                default: want = -1;                          // Up/Left/Right (always held) etc.
            endcase
            else if (prof == 3) case (pbit)                 // Guitar Freaks, both ports
                0:  want = COIN;                             // Select
                3:  want = START;                            // Start
                4:  want = GF_PICK_U;                        // Up    = the pick
                6:  want = GF_PICK_D;                        // Down  (the USB map's pick too)
                8:  want = GF_WAIL;                          // L2    = wailing
                9:  want = GF_R;                             // R2    = red fret
                13: want = GF_G;                             // Circle = green
                12: want = GF_B;                             // Triangle = blue
                default: want = -1;                          // Left/Right (always held) etc.
            endcase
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
    // one Guitar Freaks button word on each port in turn: that port's player only
    task gfcase(input [15:0] word, input [11:0] want_joy, input [8*20-1:0] what);
        integer pp;
        begin
            for (pp = 1; pp <= 2; pp = pp + 1) begin
                b1 = (pp == 1) ? word : 16'd0;
                b2 = (pp == 2) ? word : 16'd0;
                #1;
                checks = checks + 1;
                if (((pp == 1) ? j1 : j2) !== want_joy || ((pp == 1) ? j2 : j1) !== 12'd0) begin
                    fails = fails + 1;
                    $display("FAIL GF port %0d %0s (%h): joy %b / other %b, want %b", pp, what, word,
                             (pp == 1) ? j1 : j2, (pp == 1) ? j2 : j1, want_joy);
                end
            end
        end
    endtask
    // one DrumMania word: on port 1 it gives want_joy on player 1 only; on port 2, nothing
    task dmcase(input [15:0] word, input [11:0] want_joy, input [8*20-1:0] what);
        begin
            b1 = word; b2 = 16'd0; #1;
            checks = checks + 1;
            if (j1 !== want_joy || j2 !== 12'd0) begin
                fails = fails + 1;
                $display("FAIL DM port 1 %0s (%h): joy1 %b joy2 %b, want %b", what, word, j1, j2, want_joy);
            end
            b1 = 16'd0; b2 = word; #1;
            checks = checks + 1;
            if (j1 !== 12'd0 || j2 !== 12'd0) begin
                fails = fails + 1;
                $display("FAIL DM port 2 %0s (%h): joy1 %b joy2 %b, want nothing", what, word, j1, j2);
            end
        end
    endtask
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
        // Guitar Freaks: session 24's own button words, port 1 then port 2
        profile = 3;
        gfcase(16'h00a0, 12'd0,                                             "at rest (Left+Right)");
        gfcase(16'h02a0, 12'd1 << GF_R,                                     "red");
        gfcase(16'h20a0, 12'd1 << GF_G,                                     "green");
        gfcase(16'h10a0, 12'd1 << GF_B,                                     "blue");
        gfcase(16'h00b0, 12'd1 << GF_PICK_U,                                "pick");
        gfcase(16'h00a8, 12'd1 << START,                                    "start");
        gfcase(16'h00a1, 12'd1 << COIN,                                     "select");
        gfcase(16'h01a0, 12'd1 << GF_WAIL,                                  "wailing");
        gfcase(16'h22a0, (12'd1 << GF_R) | (12'd1 << GF_G),                 "red+green");
        gfcase(16'h12a0, (12'd1 << GF_R) | (12'd1 << GF_B),                 "red+blue");
        gfcase(16'h30a0, (12'd1 << GF_G) | (12'd1 << GF_B),                 "green+blue");
        gfcase(16'h32a0, (12'd1 << GF_R) | (12'd1 << GF_G) | (12'd1 << GF_B), "all three");
        gfcase(16'h32b0, (12'd1 << GF_R) | (12'd1 << GF_G) | (12'd1 << GF_B) | (12'd1 << GF_PICK_U), "all three + pick");
        // DrumMania: session 30's own button words on port 1; port 2 must give nothing
        profile = 2;
        dmcase(16'h00b0, 12'd0,                                     "at rest (Up+L+R)");
        dmcase(16'h10b0, 12'd1 << DM_HIHAT,                         "hi-hat");
        dmcase(16'h20b0, 12'd1 << DM_SNARE,                         "snare");
        dmcase(16'h02b0, 12'd1 << DM_HTOM,                          "high tom");
        dmcase(16'h08b0, 12'd1 << DM_LTOM,                          "low tom");
        dmcase(16'h40b0, 12'd1 << DM_CYM,                           "cymbal");
        dmcase(16'h01b0, 12'd1 << DM_BASS,                          "bass pedal");
        dmcase(16'h00b8, 12'd1 << START,                            "start");
        dmcase(16'h00b1, 12'd1 << COIN,                             "select");
        dmcase(16'h22b0, (12'd1 << DM_SNARE) | (12'd1 << DM_HTOM),  "snare+high tom");
        dmcase(16'h11b0, (12'd1 << DM_BASS) | (12'd1 << DM_HIHAT),  "bass+hi-hat");
        dmcase(16'h21b0, (12'd1 << DM_BASS) | (12'd1 << DM_SNARE),  "bass+snare");
        if (fails) $display("RESULT: FAIL (s573_snac_map, %0d of %0d checks)", fails, checks);
        else       $display("RESULT: PASS (s573_snac_map, %0d checks)", checks);
        $finish;
    end
endmodule
