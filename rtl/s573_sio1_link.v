// -----------------------------------------------------------------------------
// s573_sio1_link.v - the far end of SIO1's cable, for the HPS
//
// On the System 573, SIO1 runs through the security cartridge to its isolated
// RS-232 "network" port (psx-spx konamisystem573.md, "Serial port cartridges").
// DrumMania 4th Mix and later talk to the Multisession Unit over it at 115200 Bd.
// The unit is emulated on the HPS (support/s573/s573msu.cpp), so this module
// carries the line, at the byte level, between the PS1 SIO1 (psx/rtl/sio.vhd,
// psx_patches/0036) and CMD_573_SIO1 (0x66), a sub-channel of the 573 SPI mailbox
// (s573_hps_ext.v forwards every word of 0x66 here; `dout` must be valid,
// combinationally, at the strobe of the word it answers).
//
//   up   FIFO (1024 B): every byte SIO1 sends. It fills whether or not a unit is
//        attached -- the HPS reads it as a line monitor too -- and on overflow
//        drops the new byte and sets up_ovf.
//   down FIFO (1024 B): bytes for SIO1's receiver, which takes one per frame time
//        at its own rate. Only while the HPS says a unit is attached (cable in):
//        DETACH empties it.
//
// CMD_573_SIO1 protocol:
//   word0 (cmd)  up: {1, attached, dtr, rts, up_ovf, dn_ovf, up_cnt[9:0]}
//                    (bit 15 = 1: older RTL never claims 0x66 and reads 0)
//                    up_cnt saturates at 1023.
//   word1        dn: {set(15), 0.., clr_ovf(1), attached(0)} -- set=1 applies
//                    attached and, with clr_ovf, clears both sticky flags
//                up: {0, 0, 0, 0, 0, dn_free[10:0]}
//   word2..N     dn: {valid(15), 0.., byte[7:0]} -> the down FIFO when valid
//                up: {valid(15), 0.., byte[7:0]}  <- popped from the up FIFO
//                    (valid = 0: the FIFO was empty at that word)
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module s573_sio1_link (
    input  wire        clk,
    input  wire        rst,

    // ---- SIO1 (psx_mister sio1_*) ----
    input  wire        tx_stb,
    input  wire [7:0]  tx_byte,
    output wire        rx_valid,
    output wire [7:0]  rx_byte,
    input  wire        rx_take,
    input  wire        dtr,
    input  wire        rts,

    // ---- HPS: CMD_573_SIO1 words (s573_hps_ext) ----
    input  wire        stb,
    input  wire [9:0]  idx,
    input  wire [15:0] din,
    output reg  [15:0] dout,

    // the PSX core is paused (psx_top isPaused: OSD open with "Pause when OSD open",
    // or the pause button). Word 1 bit 15 carries it to the HPS, whose Multisession
    // Unit stand-in stops its clock while it is set: the unit drops a cabinet silent
    // for 10 s, and a pause is no silence (DM10 "Network error (3/--/--)" after a
    // 9-minute OSD pause, session 92, 2026-12-21).
    input  wire        paused,

    output reg         attached
);
    reg up_ovf, dn_ovf;

    wire        up_full, dn_full;
    wire [10:0] up_cnt, dn_cnt;
    wire        up_hv, dn_hv;
    wire [7:0]  up_head;

    wire up_pop  = stb && idx >= 10'd2 && up_hv;
    wire dn_push = stb && idx >= 10'd2 && din[15] && attached && !dn_full;
    wire dn_flush = rst | (stb && idx == 10'd1 && din[15] && !din[0]);

    s573_sio1_fifo u_up (
        .clk(clk), .flush(rst),
        .wr(tx_stb && !up_full), .wdata(tx_byte), .full(up_full),
        .head_v(up_hv), .head(up_head), .pop(up_pop), .count(up_cnt)
    );
    s573_sio1_fifo u_dn (
        .clk(clk), .flush(dn_flush),
        .wr(dn_push), .wdata(din[7:0]), .full(dn_full),
        .head_v(dn_hv), .head(rx_byte), .pop(rx_take && dn_hv), .count(dn_cnt)
    );
    assign rx_valid = dn_hv & attached;

    always @(posedge clk) begin
        if (rst) begin
            attached <= 1'b0;
            up_ovf   <= 1'b0;
            dn_ovf   <= 1'b0;
        end else begin
            if (tx_stb && up_full) up_ovf <= 1'b1;
            if (stb && idx >= 10'd2 && din[15] && attached && dn_full) dn_ovf <= 1'b1;
            if (stb && idx == 10'd1 && din[15]) begin
                attached <= din[0];
                if (din[1]) begin up_ovf <= 1'b0; dn_ovf <= 1'b0; end
            end
        end
    end

    wire [9:0] up_cnt_sat = up_cnt[10] ? 10'h3ff : up_cnt[9:0];
    wire [10:0] dn_free   = 11'd1024 - dn_cnt;

    always @(*) begin
        case (idx)
            10'd0:   dout = {1'b1, attached, dtr, rts, up_ovf, dn_ovf, up_cnt_sat};
`ifdef SIO1_MUT_NO_PAUSED
            10'd1:   dout = {5'd0, dn_free};
`else
            10'd1:   dout = {paused, 4'd0, dn_free};
`endif
            default: dout = {up_hv, 7'd0, up_hv ? up_head : 8'h00};
        endcase
    end
endmodule

// 1024-byte FIFO in one block RAM, with the head prefetched into a register so
// it can be answered combinationally. count = bytes held (RAM + head + in flight).
module s573_sio1_fifo (
    input  wire        clk,
    input  wire        flush,
    input  wire        wr,
    input  wire [7:0]  wdata,
    output wire        full,
    output reg         head_v,
    output reg  [7:0]  head,
    input  wire        pop,
    output wire [10:0] count
);
    reg [7:0]  mem [0:1023];
    reg [9:0]  wp, rp;
    reg        inflight;
    reg [7:0]  q;
    wire [10:0] in_ram = {1'b0, wp - rp};

    assign full  = (wp - rp) == 10'h3ff;
    assign count = in_ram + head_v + inflight;

    always @(posedge clk) begin
        if (wr && !full) mem[wp] <= wdata;
        q <= mem[rp];
    end

    always @(posedge clk) begin
        if (flush) begin
            wp <= 10'd0; rp <= 10'd0; head_v <= 1'b0; inflight <= 1'b0;
        end else begin
            if (wr && !full) wp <= wp + 10'd1;
            if (inflight) begin
                head     <= q;
                head_v   <= 1'b1;
                inflight <= 1'b0;
            end else if (pop) begin
                head_v <= 1'b0;
            end
            if (!inflight && (!head_v || pop) && wp != rp) begin
                rp       <= rp + 10'd1;      // q <= mem[rp] this edge; head next edge
                inflight <= 1'b1;
            end
        end
    end
endmodule
