// -----------------------------------------------------------------------------
// s573_snac_map.v - PS1 pad buttons -> the core's joy bits (2026-11-27)
//
// The map agreed for the PS1 DDR mat (X / O in the top corners, Triangle /
// Square in the bottom corners, Select / Start above). Pad bits are psx-spx's
// (0 Select, 3 Start, 4 Up, 5 Right, 6 Down, 7 Left, 12 Triangle, 13 Circle,
// 14 Cross, 15 Square), active-high; joy bits are the J1 positions (emu.sv):
// 0 Right, 1 Left, 2 Down, 3 Up, 4 Button 1 / Pad Up-Left, 5 Select L,
// 6 Select R, 7 Button 4 / Pad Up-Right, 8 Coin, 9 Start, 10 Service, 11 Test.
//
//   arrows            -> arrows, and nothing else: on a real DDR the panels do
//                        not move the menus (3rd Mix reads them as codes on
//                        Select Music; Extreme uses Left/Right there for Edit Data)
//   Cross   (top-L)   -> Solo: Up-Left panel     4-panel: nothing (home Back)
//   Circle  (top-R)   -> Solo: Up-Right panel    4-panel: Start (as the home ports)
//   Start             -> Start
//   Triangle (bot-L)  -> Select L                Square (bot-R) -> Select R
//   Select            -> Coin
//   Test, Service     -> never (the keyboard / USB pad keep them)
//
// Profiles (emu.sv ctl_profile): 0 DDR, 1 DDR Solo, 2 DrumMania, 3 Guitar Freaks.
// A Solo cab is one player -- its P2 JAMMA lines are player 1's extra panels -- so
// port 2 is ignored there. DrumMania takes nothing: no PS1 drum controller has
// been read yet, so it gets nothing rather than a guess.
//
// Guitar Freaks (2026-12-13): Konami's PS1 Guitar Freaks controller, read on a
// tester's SNAC port 1 (session 24, docs/2026-11-27-snac-pads.md): ID 41, a digital
// pad that holds Left + Right (0x00a0) all the time; one control per pad bit:
//   Red fret -> R2 (bit 9)    Green -> Circle (13)    Blue -> Triangle (12)
//   Pick, either direction -> Up (4)    Wailing (tilt) -> L2 (8)
//   Start -> Start (3)        Select -> Select (0)
// onto the Guitar Freaks profile's joy bits (emu.sv p1_gf / p2_gf, MAME
// INPUT_PORTS gtrfrks): 4 R, 5 G, 6 B, 7 Wailing, 3 / 2 Pick (Up / Down, as the
// USB map), 9 Start, 8 Coin. Left / Right are dropped: the guitar holds both, and
// in this profile they step the Effect Knob. Port 1 = player 1, port 2 = player 2.
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module s573_snac_map (
    input  wire [1:0]  profile,
    input  wire [15:0] btn1,       // SNAC port 1
    input  wire [15:0] btn2,       // SNAC port 2
    output wire [11:0] joy1,
    output wire [11:0] joy2
);
    function [11:0] map(input [15:0] b, input solo);
        map = {2'b00,                      // 11 Test, 10 Service
               b[3] | (~solo & b[13]),     //  9 Start
               b[0],                       //  8 Coin
               solo & b[13],               //  7 Up-Right panel (Solo)
               b[15],                      //  6 Select R
               b[12],                      //  5 Select L
               solo & b[14],               //  4 Up-Left panel (Solo)
               b[4], b[6], b[7], b[5]};    //  3 Up, 2 Down, 1 Left, 0 Right
    endfunction
    function [11:0] map_gf(input [15:0] b);
        map_gf = {2'b00,                   // 11 Test, 10 Service
                  b[3],                    //  9 Start
                  b[0],                    //  8 Coin    <- Select
                  b[8],                    //  7 Wailing <- L2
                  b[12],                   //  6 B       <- Triangle
                  b[13],                   //  5 G       <- Circle
                  b[9],                    //  4 R       <- R2
                  b[4], b[6],              //  3 / 2 Pick <- Up / Down
                  2'b00};                  //  1 / 0 Left / Right: dropped (Effect Knob)
    endfunction
    wire gf = (profile == 2'd3);
`ifdef SNAC_MAP_NAIVE
    // one map for every game and both ports (no Solo panels, port 2 always live):
    // the RED build for tb_s573_snac_map
    assign joy1 = map(btn1, 1'b0);
    assign joy2 = map(btn2, 1'b0);
`elsif SNAC_MAP_NO_GF
    // the map before 2026-12-13 (Guitar Freaks took nothing): RED for the GF rows
    assign joy1 = (profile[1] == 1'b0) ? map(btn1, profile == 2'd1) : 12'd0;
    assign joy2 = (profile == 2'd0)    ? map(btn2, 1'b0)            : 12'd0;
`else
    assign joy1 = gf ? map_gf(btn1) : (profile[1] == 1'b0) ? map(btn1, profile == 2'd1) : 12'd0;
    assign joy2 = gf ? map_gf(btn2) : (profile == 2'd0)    ? map(btn2, 1'b0)            : 12'd0;
`endif
endmodule
