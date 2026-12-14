// -----------------------------------------------------------------------------
// s573_npu.v - the e-Amusement network unit's window in PCMCIA slot 2, for the HPS
//
// GuitarFreaks 8th-11th Mix and DrumMania 7th-10th Mix reach e-AMUSEMENT through a
// separate computer, the Network PCB Unit (PWB0000100991; MAME bus/pccard/k573npu
// is a stub), cabled into PCMCIA slot 2 and "memory mapped only" (NaokiS28's
// System 573 documentation). The game drives it through a handful of 16-bit
// registers at the start of the slot-2 window, selected by bank-control bits
// [5:4] = 2 (MAME flashbank 0x8000000-0xbffffff = banks 32-47). The unit's side is
// emulated on the HPS (support/s573/s573_npu.c, s573npu.cpp); this module is the
// window and the byte pipe to it, over CMD_573_NPU (0x65), a sub-channel of the
// 573 SPI mailbox (s573_hps_ext.v forwards every word of 0x65 here; `dout` must be
// valid, combinationally, at the strobe of the word it answers).
//
// REGISTERS -- read off the game's own driver (GF11 program, docs/
// 2026-12-14-e-amusement-network-unit-research.md section 3/3b), byte offsets:
//   0x00 W  control nibble, 573 -> unit           (0x8010cd94)
//   0x02 R  status nibble, unit -> 573 ([3:0])     (0x8010cdb4)
//   0x04 W  unit reset: 0 = held, 1 = run          (0x8010c32c / 0x8010c36c)
//   0x06 R  board ID: [3:0] must read 5            (0x8010c2f4)
//   0x20 RW data FIFO: read pops the unit->573 FIFO, write pushes the 573->unit FIFO
//   0x24 R  573->unit FIFO free space, words       (0x80074ba0)
//   0x26 R  unit->573 FIFO words available         (0x800747b8)
//   0x30 W  transfer: 0x8000|n = read n words, n = write n words
//        R  words of the write transfer still to come (0 = done; 0x80074c2c)
//   0x32 R  words of the read transfer still to come (0x80074834)
//   0x34 W  573's TX byte pointer   R  unit's TX byte pointer
//   0x36 W  573's RX byte pointer   R  unit's RX byte pointer (what it consumed)
//   0x3a R  0x5963 while the unit's software is up (checked before every transfer)
//   0x3c RW scratch, read back by the link test (0x8010cdc8)
//   anything else reads 0.
// The game computes "data waiting" as rd(0x34) - its RX pointer, and only then
// reads; so a packet becomes visible to it when the unit's TX pointer moves. Here
// the HPS pushes words into the FIFO and moves the pointer once, at the end of the
// moment the HPS says so (COMMIT, word1 bit 9): the game never sees half a packet,
// even one spread over several SPI transactions (an index tops out at 1023 words).
// Popping a word the game sent moves the unit's RX pointer by 2 (its credit).
//
// A read has side effects (0x20 pops), so it acts once, at the END of the access
// (the EXP1 read strobe can stay high for several cycles; atapi.v's rd_end does the
// same), with the offset latched at its start.
//
// CMD_573_NPU (0x65) words, all answered combinationally at their strobe:
//   word0 (cmd) up: {1 (presence: older RTL never claims 0x65 and reads 0),
//                    attached, reg04, magic, ctl[3:0], ctl_writes[3:0],
//                    reset_count[3:0]} (both counts wrap)
//   word1  dn: {apply(15), attached(14), magic(13), flush_tx(12), flush_rx(11),
//               zero_ptrs(10), commit(9), 5'b0, status[3:0]} -- applied only when
//               apply = 1; commit moves the unit's TX pointer by 2 x the words
//               pushed since the last commit (they become visible to the game)
//          up: 573->unit FIFO words held (TX, what the HPS can pop)
//   word2  dn: --   up: the 573's last write to 0x34 (its TX pointer)
//   word3  dn: --   up: the 573's last write to 0x36 (its RX pointer)
//   word4  dn: P = words the HPS pops in this transaction
//          up: unit->573 FIFO free words
//   word5  dn: Q = words the HPS pushes in this transaction
//          up: {11'b0, reset_in_txn, ovf_rx, ovf_tx, rd_pending, wr_pending}
//   word6 .. 6+P-1      up: popped 573->unit words (dn ignored)
//   word6+P .. 6+P+Q-1  dn: words pushed to the unit->573 FIFO (staged until a
//                       commit)
// All flags of word1 act at its strobe, status included: zero_ptrs (the unit's side
// of a ring reset) is in place before the game can see the new status.
//
// UNIT RESET. A 573 write of 0 to 0x04 holds the unit in reset: the window falls
// back at once to what a unit fresh out of reset shows -- status 0, no magic, both
// pointers 0, both FIFOs empty -- because the game checks status == 0 right after
// it releases the reset (0x8010c378), sooner than any HPS poll. A transaction during
// which a reset happened (after its word0) is void: word1 is not applied and no word
// is popped or pushed (reset_in_txn in word5 says so), so stale state from before the
// reset can never be written over the fresh one.
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module s573_npu (
    input  wire        clk,
    input  wire        rst,

    // ---- the 573 side: slot-2 window accesses (system573_top decodes the select) ----
    input  wire        sel,            // this access is to the unit's window
    input  wire        we,             // one-cycle write strobe
    input  wire        re,             // read strobe (may last several cycles)
    input  wire [5:0]  off,            // byte offset in the window, [5:1] used
    input  wire [15:0] wdata,
    output reg  [15:0] rdata,          // combinational, for the EXP1 read mux

    // ---- HPS: CMD_573_NPU words (s573_hps_ext) ----
    input  wire        stb,
    input  wire [9:0]  idx,
    input  wire [15:0] din,
    output reg  [15:0] dout,

    output reg         attached        // the unit is plugged in (slot-2 card detect)
);
    localparam [4:0] R_CTL = 5'h00, R_STAT = 5'h01, R_RST = 5'h02, R_ID = 5'h03,
                     R_DATA = 5'h10, R_TXFREE = 5'h12, R_RXCNT = 5'h13,
                     R_XFER = 5'h18, R_RDREM = 5'h19, R_PTX = 5'h1a, R_PRX = 5'h1b,
                     R_MAGIC = 5'h1d, R_SCR = 5'h1e;

    reg  [3:0]  ctl, status;
    reg  [3:0]  ctl_writes, reset_count;
    reg         rst_in_txn;              // a unit reset since this transaction's word0
    reg         reg04, magic;
    reg  [15:0] scratch;
    reg  [15:0] g_txptr, g_rxptr;      // what the 573 wrote to 0x34 / 0x36
    reg  [15:0] u_txptr, u_rxptr;      // the unit's pointers, read at 0x34 / 0x36
    reg  [14:0] wr_rem, rd_rem;
    reg         ovf_tx, ovf_rx;
    reg  [9:0]  pops, pushes;          // P and Q of the current HPS transaction
    reg  [12:0] staged;                // words pushed since the last commit

    // ---- FIFOs ----
    wire        tx_full, rx_full, tx_hv, rx_hv;
    wire [15:0] tx_head, rx_head;
    wire [12:0] tx_cnt, rx_cnt;
    wire        flush_tx, flush_rx;

    // 573 write to 0x20 -> TX FIFO
    wire wr_data = sel && we && off[5:1] == R_DATA && attached;
    // 573 read of 0x20: pops the RX FIFO at the END of the access
    reg        re_d;
    reg  [4:0] roff;
    always @(posedge clk) begin
        re_d <= sel & re;
        if (sel & re & ~re_d) roff <= off[5:1];
    end
    wire rd_end  = re_d && !(sel && re);
`ifndef S573_NPU_MUT_POP_EACH_CYCLE
    wire rd_pop  = rd_end && roff == R_DATA && rx_hv;
`else
    // RED: pop on every cycle of the read strobe -- a 3-cycle read eats 3 words
    wire rd_pop  = sel && re && off[5:1] == R_DATA && rx_hv;
`endif

    // HPS words
    wire w1      = stb && idx == 10'd1;
    wire unit_rst = sel && we && attached && off[5:1] == R_RST && !wdata[0];
    wire hps_pop = stb && idx >= 10'd6 && (idx - 10'd6) < pops && tx_hv && !rst_in_txn;
    wire in_push = stb && idx >= 10'd6 + pops && (idx - 10'd6 - pops) < pushes && !rst_in_txn;
    wire hps_push = in_push && !rx_full;

`ifndef S573_NPU_MUT_RESET_NOVOID
    wire w1_ok = w1 && din[15] && !rst_in_txn;
`else
    // RED: a transaction that raced a unit reset still applies its (stale) word1
    wire w1_ok = w1 && din[15];
`endif
    assign flush_tx = rst | unit_rst | (w1_ok && din[12]);
    assign flush_rx = rst | unit_rst | (w1_ok && din[11]);

    s573_npu_fifo u_tx (
        .clk(clk), .flush(flush_tx),
        .wr(wr_data && !tx_full), .wdata(wdata), .full(tx_full),
        .head_v(tx_hv), .head(tx_head), .pop(hps_pop), .count(tx_cnt)
    );
    s573_npu_fifo u_rx (
        .clk(clk), .flush(flush_rx),
        .wr(hps_push), .wdata(din), .full(rx_full),
        .head_v(rx_hv), .head(rx_head), .pop(rd_pop), .count(rx_cnt)
    );

    always @(posedge clk) begin
        if (rst) begin
            attached <= 1'b0; magic <= 1'b0; reg04 <= 1'b0;
            ctl <= 4'd0; status <= 4'd0; ctl_writes <= 4'd0; reset_count <= 4'd0; rst_in_txn <= 1'b0;
            scratch <= 16'd0;
            g_txptr <= 16'd0; g_rxptr <= 16'd0; u_txptr <= 16'd0; u_rxptr <= 16'd0;
            wr_rem <= 15'd0; rd_rem <= 15'd0; ovf_tx <= 1'b0; ovf_rx <= 1'b0;
            pops <= 10'd0; pushes <= 10'd0; staged <= 13'd0;
        end else begin
            // ---- the 573 ----
            if (sel && we && attached) begin
                case (off[5:1])
                    R_CTL:  begin ctl <= wdata[3:0]; ctl_writes <= ctl_writes + 4'd1; end
                    R_RST:  reg04 <= wdata[0];
                    R_XFER: if (wdata[15]) rd_rem <= wdata[14:0]; else wr_rem <= wdata[14:0];
                    R_PTX:  g_txptr <= wdata;
                    R_PRX:  g_rxptr <= wdata;
                    R_SCR:  scratch <= wdata;
                    default: ;
                endcase
            end
            if (wr_data) begin
                if (tx_full) ovf_tx <= 1'b1;
                if (wr_rem != 15'd0) wr_rem <= wr_rem - 15'd1;
            end
            if (rd_end && roff == R_DATA && rd_rem != 15'd0) rd_rem <= rd_rem - 15'd1;

            // ---- the HPS ----
            if (stb && idx == 10'd0) rst_in_txn <= 1'b0;
            if (w1_ok) begin
                attached <= din[14];
                magic    <= din[13];
                status   <= din[3:0];
                if (!din[14]) begin wr_rem <= 15'd0; rd_rem <= 15'd0; end
                if (din[12] | din[11]) begin ovf_tx <= 1'b0; ovf_rx <= 1'b0; end
            end
            if (stb && idx == 10'd4) pops   <= din[9:0];
            if (stb && idx == 10'd5) pushes <= din[9:0];
            if (stb && idx == 10'd0) begin pops <= 10'd0; pushes <= 10'd0; end
            if (hps_pop) u_rxptr <= u_rxptr + 16'd2;
            if (in_push && rx_full) ovf_rx <= 1'b1;
`ifndef S573_NPU_MUT_COMMIT_PER_WORD
            if (w1_ok && din[9]) begin
                u_txptr <= u_txptr + {2'd0, staged, 1'b0};
                staged  <= 13'd0;
            end else if (hps_push) staged <= staged + 13'd1;
            if (flush_rx) staged <= 13'd0;
`else
            // RED: the pointer moves with every word -- the game can see half a packet
            if (hps_push) u_txptr <= u_txptr + 16'd2;
`endif
            if (w1_ok && din[10]) begin u_txptr <= 16'd0; u_rxptr <= 16'd0; staged <= 13'd0; end
            // a unit reset by the 573 (last: it wins over anything above)
            if (unit_rst) begin
                status <= 4'd0; magic <= 1'b0; u_txptr <= 16'd0; u_rxptr <= 16'd0;
                staged <= 13'd0; wr_rem <= 15'd0; rd_rem <= 15'd0;
                reset_count <= reset_count + 4'd1; rst_in_txn <= 1'b1;
            end
        end
    end

    // ---- 573 read mux ----
    wire [12:0] tx_free = (tx_cnt >= 13'd4095) ? 13'd0 : 13'd4095 - tx_cnt;
    always @(*) begin
        rdata = 16'h0000;
        if (attached) begin
            case (off[5:1])
                R_STAT:   rdata = {12'd0, status};
                R_ID:     rdata = 16'h0005;
                R_DATA:   rdata = rx_hv ? rx_head : 16'h0000;
                R_TXFREE: rdata = {3'd0, tx_free};
                R_RXCNT:  rdata = {3'd0, rx_cnt};
                R_XFER:   rdata = {1'b0, wr_rem};
                R_RDREM:  rdata = {1'b0, rd_rem};
                R_PTX:    rdata = u_txptr;
                R_PRX:    rdata = u_rxptr;
                R_MAGIC:  rdata = magic ? 16'h5963 : 16'h0000;
                R_SCR:    rdata = scratch;
                default:  rdata = 16'h0000;
            endcase
        end else begin
            rdata = 16'hFFFF;              // empty slot (MAME pccard: no device -> 0xffff)
        end
    end

    // ---- HPS read-back ----
    wire [12:0] rx_free = (rx_cnt >= 13'd4095) ? 13'd0 : 13'd4095 - rx_cnt;
    always @(*) begin
        case (idx)
            10'd0:   dout = {1'b1, attached, reg04, magic, ctl, ctl_writes, reset_count};
            10'd1:   dout = {3'd0, tx_cnt};
            10'd2:   dout = g_txptr;
            10'd3:   dout = g_rxptr;
            10'd4:   dout = {3'd0, rx_free};
            10'd5:   dout = {11'd0, rst_in_txn, ovf_rx, ovf_tx, rd_rem != 15'd0, wr_rem != 15'd0};
            default: dout = (idx - 10'd6 < pops) ? (tx_hv ? tx_head : 16'h0000) : 16'h0000;
        endcase
    end
endmodule

// 4096-word FIFO in block RAM, head prefetched into a register so it can be answered
// combinationally (as s573_sio1_fifo, 16 bits wide). count = words held.
module s573_npu_fifo (
    input  wire        clk,
    input  wire        flush,
    input  wire        wr,
    input  wire [15:0] wdata,
    output wire        full,
    output reg         head_v,
    output reg  [15:0] head,
    input  wire        pop,
    output wire [12:0] count
);
    reg [15:0] mem [0:4095];
    reg [11:0] wp, rp;
    reg        inflight;
    reg [15:0] q;
    wire [12:0] in_ram = {1'b0, wp - rp};

    assign full  = (wp - rp) == 12'hfff;
    assign count = in_ram + head_v + inflight;

    always @(posedge clk) begin
        if (wr && !full) mem[wp] <= wdata;
        q <= mem[rp];
    end

    always @(posedge clk) begin
        if (flush) begin
            wp <= 12'd0; rp <= 12'd0; head_v <= 1'b0; inflight <= 1'b0;
        end else begin
            if (wr && !full) wp <= wp + 12'd1;
            if (inflight) begin
                head     <= q;
                head_v   <= 1'b1;
                inflight <= 1'b0;
            end else if (pop) begin
                head_v <= 1'b0;
            end
            if (!inflight && (!head_v || pop) && wp != rp) begin
                rp       <= rp + 12'd1;
                inflight <= 1'b1;
            end
        end
    end
endmodule
