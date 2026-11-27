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
// Only the DDR profiles take SNAC input: no DrumMania / Guitar Freaks controller
// has been read yet, so they get nothing rather than a guess. A Solo cab is one
// player -- its P2 JAMMA lines are player 1's extra panels -- so port 2 is
// ignored there.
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
`ifdef SNAC_MAP_NAIVE
    // one map for every game and both ports (no Solo panels, port 2 always live):
    // the RED build for tb_s573_snac_map
    assign joy1 = map(btn1, 1'b0);
    assign joy2 = map(btn2, 1'b0);
`else
    assign joy1 = (profile[1] == 1'b0) ? map(btn1, profile == 2'd1) : 12'd0;
    assign joy2 = (profile == 2'd0)    ? map(btn2, 1'b0)            : 12'd0;
`endif
endmodule
