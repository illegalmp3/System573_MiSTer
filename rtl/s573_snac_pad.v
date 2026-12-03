// -----------------------------------------------------------------------------
// s573_snac_pad.v - PS1 controllers on the SNAC ports, read by the fabric
//
// A System 573 has no PS1 controller port: the games read panels and buttons
// as JAMMA lines (MAME ksys573.cpp INPUT_PORTS konami573 / ddr / ddrsolo). So a
// PS1 pad on SNAC is polled here, by the core itself, and its buttons are
// turned into the same joy bits a USB pad gives (emu.sv) -- the game never
// knows. Nothing here is a 573 device; it stands in for the player's hands.
//
// The poll is the standard read (psx-spx "Controllers - Communication
// Sequence" / "Standard Digital/Analog Controllers"):
//   send 01 42 00 00 00    reply HiZ, ID low, 5A, switches lo, switches hi
// ID 41 = digital pad, 73 = analog pad in analog mode, 53 = analog stick; a
// dance mat is a digital pad. Switch bits are 0 = pressed, bit 0 Select, 3
// Start, 4 Up, 5 Right, 6 Down, 7 Left, 8 L2, 9 R2, 10 L1, 11 R1, 12 Triangle,
// 13 Circle, 14 Cross, 15 Square. An analog pad sends more bytes after these;
// we deselect after the switches, which ends the packet. The device pulls /ACK
// low after every byte but the last of the packet; no /ACK within 100 us (the
// kernel's timeout, psx-spx) means no device.
//
// Bit timing is s573_wio_port's (the White I/O reader routine's ~219 kHz,
// already proven on real cards on SNAC): CLK low + CMD, DAT sampled 2.11 us
// later, CLK high 0.2 us after that, 2.32 us high. After an /ACK the routine's
// own 7 us settle is kept, with /ACK required high again before the next byte.
//
// SHARING THE CABLE. On a PS1 port the pad and the memory card share every
// line but /SEL's meaning: 01 addresses the pad, 81 the card. The card side is
// s573_wio_port, driven from the HPS. The two must take turns:
//   * this module raises `hold` and, two cycles later, takes the cable only
//     if the card engine reports `bus_quiet` (idle, nothing pending, both /SEL
//     high); otherwise it lets go and retries 16 us later. While `hold` is up
//     the card engine queues whatever the HPS asks of it and ignores /ACK
//     edges -- a pad's /ACK must not land in the reader's /ACK latch.
//   * `hold` stays up 20 us after our /SEL rises, past the /ACK filter.
//   * 2026-11-29: `hold` is only RAISED while the card engine already reports
//     `bus_quiet`. It masks the card engine's /ACK latch, and the first version
//     raised it for a few cycles on every retry -- every 16 us all through a card
//     packet -- so a card /ACK that fell inside one of those windows was lost and
//     the reader's byte failed (~1% of bytes: a real card on SNAC failed most frame
//     reads with the pads on; session 11 log, tb_s573_snac_pad G2). The two-cycle
//     re-check after raising it stays, for a start that lands in between.
//   * 2026-11-29 (2): and only once the card side has been idle, with both /SEL
//     and /ACK high, for over 100 us. The reader ends each frame of a multi-frame
//     read by raising /SEL, and with a poll always waiting by then (a frame holds
//     /SEL ~20 ms) the poll's select followed one fabric cycle later: the pad,
//     still ignoring the card's 81 packet, saw a ~100 ns /SEL-high glitch, not a
//     new packet, and stayed deaf. A PS1 never re-selects that fast. Every poll
//     between frames failed; three in a row and the pad read as unplugged for
//     ~0.3 s through the reader's 16-20 frame reads (session 16 log, 97.3-97.7 s;
//     tb_s573_snac_pad I: 48 of 48 such polls fail without this). The same wait
//     covers a card's /ACK after the frame's end byte (psx-spx: non-Sony cards
//     send more bytes after the end flag), which any /ACK restarts. While a
//     multi-frame read runs, the pad is read in the gaps between frames that are
//     long enough; otherwise its last buttons are held.
// A card packet keeps /SEL low from its first byte to its last, so a poll can
// never cut into one; at worst a poll waits for a card packet to finish.
//
// Pins as the PSX core drives a PS1 port adapter (psx/PSX.sv, s573_wio_port):
// USER_OUT[1] = /SEL port 1, [0] = /SEL port 2, [2] = CMD, [5] = CLK, the
// rest 1; USER_IN[3] = /ACK (low after four consecutive low samples, the PSX
// core's filter), USER_IN[4] = DAT.
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module s573_snac_pad #(
    parameter integer CLK_HZ  = 33_868_800,
    parameter integer POLL_US = 1000          // each enabled port once per period
)(
    input  wire        clk,
    input  wire        rst,
    input  wire [1:0]  en,                    // [0] SNAC port 1, [1] port 2
    // the cable, shared with s573_wio_port
    input  wire        bus_quiet,
    output reg         hold,
    output reg         own,                   // our pins are the ones driven
    output wire [6:0]  user_out,
    input  wire [6:0]  user_in,
    // what the pads said (active-high, psx-spx bit order; 0 when not connected)
    output reg  [1:0]  conn,
    output reg  [15:0] btn1,
    output reg  [15:0] btn2,
    output reg  [7:0]  id1,
    output reg  [7:0]  id2,
    // 16-bit (2026-11-29; 8-bit before): at ~1 kHz an 8-bit count wrapped every
    // 256 ms, so the log, which samples it from Main's loop, lost whole wraps across
    // a 2 s Main stall. 16 bits wrap every ~65 s.
    output reg  [15:0] polls1,                // good polls, wrapping
    output reg  [15:0] polls2,
    output reg  [15:0] waits                  // polls that waited for the card, wrapping
);
    localparam integer T_SAMPLE_  = (139 * (CLK_HZ / 1000) + 32999) / 66000;
    localparam integer T_SAMPLE7_ = (141 * (CLK_HZ / 1000) + 32999) / 66000;
    localparam integer T_TOHIGH_  = (13  * (CLK_HZ / 1000) + 32999) / 66000;
    localparam integer T_HIGH_    = (153 * (CLK_HZ / 1000) + 32999) / 66000;
    localparam integer T_US_      = (CLK_HZ + 500000) / 1000000;
    localparam integer T_SAMPLE   = (T_SAMPLE_  < 1) ? 1 : T_SAMPLE_;
    localparam integer T_SAMPLE7  = (T_SAMPLE7_ < 1) ? 1 : T_SAMPLE7_;
    localparam integer T_TOHIGH   = (T_TOHIGH_  < 1) ? 1 : T_TOHIGH_;
    localparam integer T_HIGH     = (T_HIGH_    < 1) ? 1 : T_HIGH_;
    localparam integer T_US       = (T_US_      < 1) ? 1 : T_US_;

    localparam [11:0] US_SEL     = 12'd21;    // /SEL low -> first byte (>= 20 us: the
                                              // first us_tick can come at any phase)
    localparam [11:0] US_ACK_TMO = 12'd100;   // psx-spx: the kernel's /ACK timeout
    localparam [11:0] US_ACK_SET = 12'd7;     // the reader routine's settle
    localparam [11:0] US_LAST    = 12'd4;     // last byte -> /SEL high
    localparam [11:0] US_RELEASE = 12'd20;    // /SEL high -> let the card have it
    localparam [11:0] US_BACKOFF = 12'd16;    // card had the cable -> retry
    localparam [11:0] US_QUIET   = 12'd101;   // card side idle, /SEL + /ACK high, before a poll (> 100 us whole: the us tick's phase is free)

    // ---- inputs: /ACK filter and DAT sync ----
    reg [3:0] ack_s;
    reg [1:0] dat_s;
    reg       ack_low;
    always @(posedge clk) begin
        ack_s   <= {ack_s[2:0], user_in[3]};
        dat_s   <= {dat_s[0], user_in[4]};
        ack_low <= (ack_s == 4'b0000);
    end

    // ---- the poll period: 1 us strobe, then POLL_US of them ----
    reg  [5:0]  div;
    wire        us_tick = (div == T_US - 1);
    reg  [11:0] per;
    always @(posedge clk) begin
        if (rst) begin div <= 6'd0; per <= 12'd0; end
        else begin
            div <= us_tick ? 6'd0 : div + 6'd1;
            if (us_tick) per <= (per == POLL_US - 1) ? 12'd0 : per + 12'd1;
        end
    end
    wire period_tick = us_tick && (per == POLL_US - 1);

    // how long the card side has been idle with /SEL and /ACK released (saturating,
    // us). Held, not cleared, while we own the cable: our own poll is not card
    // activity, and the next port's poll may follow it at once (2026-12-02: clearing
    // it here made every port-2 poll wait 100 us after port 1's and count as
    // "waited for the card reader" -- session 17: waits = polls).
    reg  [6:0] quiet_us;
    always @(posedge clk) begin
`ifdef SNAC_PAD_QUIET_CLR_OWN
        if (rst || !bus_quiet || ack_low || own) quiet_us <= 7'd0;
`else
        if (rst || !bus_quiet || (ack_low && !own)) quiet_us <= 7'd0;
`endif
        else if (us_tick && !own && quiet_us != 7'h7f) quiet_us <= quiet_us + 7'd1;
    end
`ifdef SNAC_PAD_NO_SETTLE
    wire settled = 1'b1;                      // the version that polled straight away
`else
    wire settled = (quiet_us >= US_QUIET);
`endif

    // ---- the engine ----
    localparam S_IDLE = 4'd0, S_REQ = 4'd1, S_BACKOFF = 4'd2, S_SELW = 4'd3,
               S_LOW = 4'd4, S_TOHIGH = 4'd5, S_HIGH = 4'd6, S_ACKW = 4'd7,
               S_ACKSET = 4'd8, S_LAST = 4'd9, S_RELEASE = 4'd10;
    reg [3:0]  st;
    reg [1:0]  pend;
    reg        port;                 // 0 = SNAC port 1, 1 = port 2
    reg [7:0]  cnt;
    reg [11:0] us_left;
    reg [2:0]  bitn;
    reg [2:0]  byten;                // 0..4
    reg [7:0]  sh, rx;
    reg [7:0]  r_id, r_lo;
    reg        ok;                   // the packet so far is a good one
    reg        clk_o, cmd_o, sel1_n, sel2_n;
    reg [1:0]  fails1, fails2;
    reg        waited;               // this poll has already counted a wait

    function [7:0] tx_byte(input [2:0] n);
        tx_byte = (n == 3'd0) ? 8'h01 : (n == 3'd1) ? 8'h42 : 8'h00;
    endfunction

    // count microseconds in us_left; `us_done` the cycle it runs out
    wire us_done = us_tick && (us_left == 12'd1);

    task finish_poll;
        begin
            sel1_n <= 1'b1; sel2_n <= 1'b1;
            clk_o <= 1'b1; cmd_o <= 1'b1;
            us_left <= US_RELEASE;
            st <= S_RELEASE;
        end
    endtask

    always @(posedge clk) begin
        if (rst) begin
            st <= S_IDLE; pend <= 2'b00; port <= 1'b0;
            hold <= 1'b0; own <= 1'b0;
            clk_o <= 1'b1; cmd_o <= 1'b1; sel1_n <= 1'b1; sel2_n <= 1'b1;
            conn <= 2'b00; btn1 <= 16'd0; btn2 <= 16'd0; id1 <= 8'd0; id2 <= 8'd0;
            polls1 <= 16'd0; polls2 <= 16'd0; waits <= 16'd0;
            fails1 <= 2'd0; fails2 <= 2'd0; waited <= 1'b0;
        end else begin
            if (period_tick) pend <= pend | en;
            // a port switched off reads as nothing connected at once
            if (!en[0]) begin conn[0] <= 1'b0; btn1 <= 16'd0; id1 <= 8'd0; end
            if (!en[1]) begin conn[1] <= 1'b0; btn2 <= 16'd0; id2 <= 8'd0; end
            if (us_tick && us_left != 12'd0) us_left <= us_left - 12'd1;

            case (st)
            S_IDLE: begin
`ifdef SNAC_PAD_HOLD_ANYTIME
                if ((pend & en) != 2'b00) begin               // the first version
`else
                if ((pend & en) != 2'b00 && bus_quiet && settled) begin
`endif
                    port <= !(pend[0] & en[0]);
                    hold <= 1'b1;
                    cnt  <= 8'd0;
                    st   <= S_REQ;
                end else if ((pend & en) != 2'b00 && !waited) begin
                    waits  <= waits + 16'd1;                  // the card has the cable
                    waited <= 1'b1;
                end
            end
            S_REQ: begin                         // hold is up; give the card engine
                cnt <= cnt + 8'd1;               // two cycles to see it, then look
                if (cnt == 8'd2) begin
`ifdef SNAC_PAD_NOHOLD
                    if (1'b1) begin
`else
                    if (bus_quiet) begin
`endif
                        own <= 1'b1;
                        waited <= 1'b0;
                        if (port) sel2_n <= 1'b0; else sel1_n <= 1'b0;
                        clk_o <= 1'b1; cmd_o <= 1'b1;
                        us_left <= US_SEL;
                        byten <= 3'd0; ok <= 1'b1;
                        st <= S_SELW;
                    end else begin
                        hold <= 1'b0;
                        waits <= waits + 16'd1;
                        us_left <= US_BACKOFF;
                        st <= S_BACKOFF;
                    end
                end
            end
            S_BACKOFF: if (us_done) st <= S_IDLE;
            S_SELW: if (us_done || us_left == 12'd0) begin
                // start a byte: /ACK must be released first
                if (ack_low) begin ok <= 1'b0; finish_poll; end
                else begin
                    sh <= tx_byte(byten);
                    bitn <= 3'd0;
                    clk_o <= 1'b0; cmd_o <= tx_byte(byten) & 8'h01;
                    cnt <= 8'd0;
                    st <= S_LOW;
                end
            end
            S_LOW: begin
                cnt <= cnt + 8'd1;
                if (cnt == ((bitn == 3'd7) ? T_SAMPLE7 : T_SAMPLE) - 1) begin
                    rx  <= {dat_s[1], rx[7:1]};          // LSB first
                    cnt <= 8'd0;
                    st  <= S_TOHIGH;
                end
            end
            S_TOHIGH: begin
                cnt <= cnt + 8'd1;
                if (cnt == T_TOHIGH - 1) begin
                    clk_o <= 1'b1;
                    cnt <= 8'd0;
                    if (bitn == 3'd7) begin
                        // the byte is in: rx holds it
                        if (byten == 3'd1) r_id <= rx;
                        if (byten == 3'd2 && rx != 8'h5a) ok <= 1'b0;
                        if (byten == 3'd3) r_lo <= rx;
                        if (byten == 3'd4) begin
                            us_left <= US_LAST;
                            st <= S_LAST;
                        end else if (byten == 3'd2 && rx != 8'h5a) begin
                            finish_poll;                 // not a controller reply
                        end else begin
                            us_left <= US_ACK_TMO;
                            st <= S_ACKW;
                        end
                    end else
                        st <= S_HIGH;
                end
            end
            S_HIGH: begin
                cnt <= cnt + 8'd1;
                if (cnt == T_HIGH - 1) begin
                    bitn  <= bitn + 3'd1;
                    sh    <= {1'b0, sh[7:1]};
                    clk_o <= 1'b0; cmd_o <= sh[1];
                    cnt   <= 8'd0;
                    st    <= S_LOW;
                end
            end
            S_ACKW: begin
                if (ack_low) begin
                    us_left <= US_ACK_SET;
                    st <= S_ACKSET;
                end else if (us_done) begin              // no /ACK: no pad
                    ok <= 1'b0;
                    finish_poll;
                end
            end
            S_ACKSET: if (us_done) begin
                if (ack_low) begin ok <= 1'b0; finish_poll; end   // stuck low
                else begin
                    byten <= byten + 3'd1;
                    us_left <= 12'd0;
                    st <= S_SELW;                        // starts the next byte now
                end
            end
            S_LAST: if (us_done) begin
                if (ok) begin
                    if (port) begin
                        btn2 <= ~{rx, r_lo}; id2 <= r_id; conn[1] <= 1'b1;
                        polls2 <= polls2 + 16'd1; fails2 <= 2'd0;
                    end else begin
                        btn1 <= ~{rx, r_lo}; id1 <= r_id; conn[0] <= 1'b1;
                        polls1 <= polls1 + 16'd1; fails1 <= 2'd0;
                    end
                end
                finish_poll;
            end
            S_RELEASE: if (us_done) begin
                // a failed poll: three in a row and the pad is gone
                if (!ok) begin
                    if (port) begin
                        if (fails2 == 2'd2) begin conn[1] <= 1'b0; btn2 <= 16'd0; id2 <= 8'd0; end
                        else fails2 <= fails2 + 2'd1;
                    end else begin
                        if (fails1 == 2'd2) begin conn[0] <= 1'b0; btn1 <= 16'd0; id1 <= 8'd0; end
                        else fails1 <= fails1 + 2'd1;
                    end
                end
                pend[port] <= 1'b0;
                own  <= 1'b0;
                hold <= 1'b0;
                st   <= S_IDLE;
            end
            default: st <= S_IDLE;
            endcase
        end
    end

    // registered pins, released (all 1) whenever we do not own the cable
    reg [6:0] uo;
    always @(posedge clk)
        uo <= own ? {1'b1, clk_o, 1'b1, 1'b1, cmd_o, sel1_n, sel2_n} : 7'h7f;
    assign user_out = uo;
endmodule
