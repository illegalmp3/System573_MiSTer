// tb_s573_snac_pad.v -- PS1 pads on SNAC (rtl/s573_snac_pad.v), sharing the cable
// with the White I/O card engine (rtl/s573_wio_port.v) the way emu.sv wires them:
// USER_OUT = pad poller's pins while it owns the cable, else the card engine's.
//
// Behavioural devices, from psx-spx ("Controller and Memory Card Signals",
// "Controllers - Communication Sequence"): data out on CLK falling edges and in
// on rising edges, LSB first; /ACK pulled low ~10 us after a byte for 3 us,
// except after the last byte of the packet; a pad answers only a packet that
// starts 01, a card only one that starts 81; DAT and /ACK are open-drain
// (wired-AND here). Pad reply to 01 42 00 00 00: FF, ID, 5A, switches lo, hi.
//
//   A. digital pad on port 1: connected, ID 41, buttons decoded (Up + Circle)
//   B. it received exactly 01 42 00 00 00
//   C. nothing on port 2: not connected, buttons 0
//   D. a button change reaches btn1 within two poll periods
//   E. an analog pad (ID 73, more bytes): still read correctly
//   F. pad unplugged: disconnected, buttons 0 (after three failed polls)
//   G. the card selected by the HPS (/SEL low between bytes): no poll cuts in
//   H. the HPS starts a card byte WHILE a poll has the cable: queued, then it
//      runs and returns the card's byte with /ACK seen -- the pad's /ACKs must
//      not have landed in the reader's latch. (RED under SNAC_PAD_NOHOLD, the
//      card engine as it was before the cable was shared.)
//   I. clock phases ~2.3 us; /SEL low >= 20 us before the first clock
//   always: the card engine never runs while the poller owns the cable
// `+red`: the poller disabled (en = 0) -> A fails (RED).
`timescale 1ns/1ps
module tb_s573_snac_pad;
    reg clk = 0, rst = 1;
    always #14.76 clk = ~clk;            // 33.8688 MHz

    reg  [1:0] en = 2'b11;
    wire       hold, own, quiet;
    wire [6:0] pad_uo, wio_uo;
    wire [1:0] conn;
    wire [15:0] btn1, btn2;
    wire [7:0] id1, id2;
    wire [15:0] polls1, polls2, waits;

    // the cable: emu.sv's mux
    wire [6:0] uo = own ? pad_uo : wio_uo;
    wire sel1_n = uo[1], sel2_n = uo[0], cmd = uo[2], sclk = uo[5];
    reg  pad1_dat = 1, pad1_ack = 1, pad2_dat = 1, pad2_ack = 1, card_dat = 1, card_ack = 1;
    wire dat_w = pad1_dat & pad2_dat & card_dat;
    wire ack_w = pad1_ack & pad2_ack & card_ack;
    wire [6:0] ui = {1'b1, 1'b1, dat_w, ack_w, 1'b1, 1'b1, 1'b1};

    s573_snac_pad #(.CLK_HZ(33_868_800), .POLL_US(1000)) dut (
        .clk(clk), .rst(rst), .en(en), .bus_quiet(quiet), .hold(hold), .own(own),
        .user_out(pad_uo), .user_in(ui),
        .conn(conn), .btn1(btn1), .btn2(btn2), .id1(id1), .id2(id2),
        .polls1(polls1), .polls2(polls2), .waits(waits));

    reg        reg_we = 0, latch_clr = 0, xfer_start = 0;
    reg  [7:0] reg_val = 8'hff, xfer_cmd = 0;
    reg [15:0] xfer_to = 0;
    wire       busy, done;
    wire [1:0] result;
    wire [7:0] rx_byte;
    s573_wio_port #(.CLK_HZ(33_868_800)) wio (
        .clk(clk), .rst(rst), .en(1'b1), .hold(hold), .quiet(quiet),
        .reg_we(reg_we), .reg_val(reg_val), .latch_clr(latch_clr),
        .xfer_start(xfer_start), .xfer_cmd(xfer_cmd), .xfer_timeout_us(xfer_to),
        .busy(busy), .done(done), .result(result), .rx_byte(rx_byte),
        .user_out(wio_uo), .user_in(ui));

    integer fails = 0, checks = 0;
    task check(input cond, input [511:0] what);
        begin checks = checks + 1; if (!cond) begin fails = fails + 1; $display("FAIL %0s", what); end end
    endtask

    // ---- pad on port 1 ----
    reg        p1_present = 1, p1_analog = 0;
    reg [15:0] p1_sw = 16'hffff;          // 0 = pressed
    reg  [7:0] p1_got [0:8];
    integer    p1n = 0, p1b = 0, p1_pkts = 0;
    reg        p1_act = 0;
    reg  [7:0] p1_in;
    function [7:0] p1_reply(input integer n);
        case (n)
        0: p1_reply = 8'hff;
        1: p1_reply = p1_analog ? 8'h73 : 8'h41;
        2: p1_reply = 8'h5a;
        3: p1_reply = p1_sw[7:0];
        4: p1_reply = p1_sw[15:8];
        default: p1_reply = 8'h80;        // analog sticks centred
        endcase
    endfunction
    // A real pad is a microcontroller watching /SEL in firmware: a /SEL rise it
    // has not seen leaves it deaf (still "not addressed to me" from the card's 81)
    // for the next packet. Modelled as: /SEL must have been high >= 2 us for the
    // pad to re-arm. A PS1 never selects again within microseconds of a deselect;
    // the poller once did, one fabric cycle after a card frame (session 16).
    real p1_rise = -1e9, sel1_hi_before = 1e9, min_sel1_hi_after_card = 1e9;
    reg  p1_after_card = 0;
    always @(negedge sel1_n) begin
        sel1_hi_before = $realtime - p1_rise;
        if (own && p1_after_card && sel1_hi_before < min_sel1_hi_after_card)
            min_sel1_hi_after_card = sel1_hi_before;
        p1_after_card = !own;
        p1n = 0; p1b = 0; p1_act = p1_present && sel1_hi_before >= 2000;
    end
    always @(posedge sel1_n) begin p1_rise = $realtime; p1_act = 0; pad1_dat = 1; end
    always @(negedge sclk) if (!sel1_n && p1_act) pad1_dat = p1_reply(p1n) >> p1b;
    always @(posedge sclk) if (!sel1_n && p1_act) begin
        p1_in = {cmd, p1_in[7:1]};
        p1b = p1b + 1;
        if (p1b == 8) begin
            p1b = 0;
            p1_got[p1n] = p1_in;
            if (p1n == 0 && p1_in != 8'h01) begin p1_act = 0; pad1_dat = 1; end
            else begin
                if (p1n == 4) p1_pkts = p1_pkts + 1;
                if (p1n < (p1_analog ? 8 : 4))      // no /ACK after the last byte
                    fork begin #10000 pad1_ack = 0; #3000 pad1_ack = 1; end join_none
                p1n = p1n + 1;
            end
        end
    end

    // ---- a memory card on port 1 too (answers 81 only) ----
    integer    cn = 0, cb = 0;
    reg        c_act = 0;
    reg  [7:0] c_in, c_out = 8'h5c;
    integer    card_ack_dly = 12000;   // ns after the byte (G2 sweeps it, as a real card jitters)
    always @(negedge sel1_n) begin cn = 0; cb = 0; c_act = 1; end
    always @(posedge sel1_n) begin c_act = 0; card_dat = 1; end
    always @(negedge sclk) if (!sel1_n && c_act && cn > 0) card_dat = c_out >> cb;
    always @(posedge sclk) if (!sel1_n && c_act) begin
        c_in = {cmd, c_in[7:1]};
        cb = cb + 1;
        if (cb == 8) begin
            cb = 0;
            if (cn == 0 && c_in != 8'h81) begin c_act = 0; card_dat = 1; end
            else begin
                fork begin #(card_ack_dly) card_ack = 0; #3000 card_ack = 1; end join_none
                cn = cn + 1;
            end
        end
    end

    // ---- clock and select timing, seen by the devices ----
    real last_fall = 0, last_rise = 0, min_low = 1e9, min_high = 1e9, sel_fall = 0, min_sel_setup = 1e9;
    reg  first_clk = 0;
    always @(negedge sel1_n) begin sel_fall = $realtime; first_clk = 1; end
    always @(negedge sclk) if (!sel1_n) begin
        if (first_clk) begin
            if ($realtime - sel_fall < min_sel_setup) min_sel_setup = $realtime - sel_fall;
            first_clk = 0;
        end
        if (last_rise > 0 && $realtime - last_rise < min_high && $realtime - last_rise < 5000)
            min_high = $realtime - last_rise;
        last_fall = $realtime;
    end
    always @(posedge sclk) if (!sel1_n) begin
        if ($realtime - last_fall < min_low) min_low = $realtime - last_fall;
        last_rise = $realtime;
    end

    // ---- H2: a card select applied after a poll -> its first clock (the card engine's
    //      pins only: own = 0). The HPS sends the select and the byte as two SPI
    //      transactions, microseconds apart; queued behind a poll they used to land
    //      one cycle apart (2026-11-29, a real card on SNAC failed its multi-frame read). ----
    real card_sel_t = 0, card_gap = -1;
    reg  card_arm = 0, card_watch = 0;
    always @(negedge sel1_n) if (card_arm && !own) begin card_sel_t = $realtime; card_watch = 1; end
    always @(negedge sclk) if (card_watch && !own && !sel1_n) begin
        card_gap = $realtime - card_sel_t; card_watch = 0; card_arm = 0;
    end

    // ---- invariant: the card engine never clocks while the poller owns the cable ----
    integer clash = 0;
    always @(posedge clk) if (!rst && own && wio.es != 3'd0) clash = clash + 1;
    // ---- invariant (2026-11-29, session 11): `hold` masks the card engine's /ACK
    //      latch, so it may only go up while the card side is idle with both /SEL
    //      high -- never in the middle of a card packet, where a card /ACK falling
    //      inside the mask is lost and the reader's byte fails. ----
    integer hold_bad = 0;
    // every port-1 poll that ended without a good reply (the pad there is present
    // except in F, so in I each one is a poll the card side spoiled; port 2 is
    // empty and its polls fail by design)
    reg     i_on = 0, i_conn_d = 1;
    integer i_drops = 0;
    always @(posedge clk) begin
        i_conn_d <= conn[0];
        if (i_on && i_conn_d && !conn[0]) i_drops = i_drops + 1;
    end
    integer pad_fails = 0;
    always @(posedge clk) if (!rst && dut.st == 4'd10 && dut.us_done && !dut.ok && dut.port == 1'b0)
        pad_fails = pad_fails + 1;
    always @(posedge clk) if (!rst && hold && !own && (wio.es != 3'd0 || wio.creg[3:2] != 2'b11))
        hold_bad = hold_bad + 1;

    // ---- HPS-side card operations (as tb_s573_wio_port) ----
    task wreg(input [7:0] v);
        begin @(posedge clk) begin reg_we <= 1; reg_val <= v; end @(posedge clk) reg_we <= 0; repeat (6) @(posedge clk); end
    endtask
    task clrl;
        begin @(posedge clk) latch_clr <= 1; @(posedge clk) latch_clr <= 0; end
    endtask
    task xfer_go(input [7:0] c, input [15:0] to);
        begin @(posedge clk) begin xfer_start <= 1; xfer_cmd <= c; xfer_to <= to; end @(posedge clk) xfer_start <= 0; end
    endtask
    task xfer_wait;
        begin @(posedge clk); @(posedge clk); while (busy) @(posedge clk); end
    endtask

    integer i, t0, p0, w0;
    initial begin
        if ($test$plusargs("red")) en = 2'b00;
        repeat (5) @(posedge clk); rst <= 0;

        // A/B/C: a few poll periods with Up + Circle held
        p1_sw = ~16'h2010;
        #(5_000_000);
        $display("  A: conn=%b id1=%h btn1=%h polls1=%0d | id2=%h btn2=%h polls2=%0d pkts=%0d",
                 conn, id1, btn1, polls1, id2, btn2, polls2, p1_pkts);
        check(conn[0] == 1'b1 && id1 == 8'h41, "A: digital pad on port 1 connected, ID 41");
        check(btn1 == 16'h2010, "A: Up + Circle decoded (active-high, psx-spx bit order)");
        check(polls1 >= 4 && p1_pkts >= 4, "A: about one poll per millisecond");
        // no card activity here, so nothing waited for the card (2026-12-02: the
        // settle once made port 2's poll wait behind port 1's, every period)
        $display("  A: waits %0d over %0d port-1 polls with the card side idle", waits, polls1);
        check(waits == 0, "A: no 'waited for the card' with the card side idle (both ports enabled)");
        // the log samples these from Main's loop, which stalls for 2+ s: 8 bits wrap
        // every 256 polls (256 ms), 16 bits every ~65 s (2026-11-29)
        check($bits(dut.polls1) >= 16 && $bits(dut.polls2) >= 16 && $bits(dut.waits) >= 16,
              "A: poll / wait counters are 16-bit (no wrap inside a Main stall)");
        check(p1_got[0] == 8'h01 && p1_got[1] == 8'h42 && p1_got[2] == 8'h00 &&
              p1_got[3] == 8'h00 && p1_got[4] == 8'h00, "B: the pad received 01 42 00 00 00");
        check(conn[1] == 1'b0 && btn2 == 16'd0 && polls2 == 0, "C: nothing on port 2");
        $display("  I: clock low %0.0f ns, high %0.0f ns, /SEL->first clock %0.0f ns",
                 min_low, min_high, min_sel_setup);
        check(min_low > 2200 && min_low < 2500 && min_high > 2200 && min_high < 2600,
              "I: clock phases ~2.3 us (the reader routine's ~219 kHz)");
        check(min_sel_setup >= 20000, "I: /SEL low >= 20 us before the first clock");

        // D: a press reaches btn1 within two periods
        p1_sw = ~16'h0040;                  // Down only
        t0 = $time;
        while (btn1 != 16'h0040 && $time - t0 < 3_000_000) @(posedge clk);
        $display("  D: Down seen after %0d us", ($time - t0) / 1000);
        check(btn1 == 16'h0040 && ($time - t0) <= 2_000_000, "D: change within two poll periods");

        // E: analog pad
        p1_analog = 1; p1_sw = ~16'h8001;   // Square + Select
        #(3_000_000);
        check(id1 == 8'h73 && btn1 == 16'h8001 && conn[0], "E: analog pad (ID 73) read, extra bytes cut off");
        p1_analog = 0;

        // G: the HPS selects the card and leaves /SEL low between bytes (as the
        //    reader program does across a packet); no poll may cut in
        while (own || hold) @(posedge clk);  // not mid-poll (that poll would count)
        w0 = waits; p0 = polls1;
        wreg(8'hfb);                         // /SEL port 1 low, CLK high
        xfer_go(8'h81, 16'd40); xfer_wait;
        check(result == 0 && rx_byte == 8'hff, "G: card answers its address byte");
        #(3_000_000);                        // /SEL held low for 3 ms of "HPS think time"
        $display("  G: polls during the card packet %0d, waits %0d", polls1 - p0, waits - w0);
        check(polls1 == p0, "G: no poll while the card packet holds /SEL");
        check(waits != w0, "G: the poller saw the card had the cable");
        c_out = 8'h3c;
        xfer_go(8'h52, 16'd40); xfer_wait;
        check(result == 0 && rx_byte == 8'h3c, "G: card byte after the wait");
        // a long card packet (as a frame read: ~140 bytes, each /ACKed) while polls queue up
        begin : longpkt
            integer k, bad;
            bad = 0;
            for (k = 0; k < 300; k = k + 1) begin
                c_out = k[7:0];
                card_ack_dly = 6000 + ((k * 7919) % 20000) + (k % 31);   // 6..26 us, ns steps
                xfer_go(8'h00, 16'd40); xfer_wait;
                if (result != 0 || rx_byte != k[7:0]) bad = bad + 1;
            end
            card_ack_dly = 12000;
            $display("  G2: 300 card bytes in one packet with polls waiting: %0d failed", bad);
            check(bad == 0, "G2: every card byte of a long packet gets its /ACK");
        end
        wreg(8'hff); clrl;
        #(2_000_000);
        check(polls1 != p0 && conn[0], "G: polling resumes after the card packet");

        // H: a card op lands while a poll has the cable
        while (!own) @(posedge clk);
        repeat (200) @(posedge clk);         // mid-poll
        c_out = 8'h77;
        card_arm = 1;
        wreg(8'hfb);
        xfer_go(8'h81, 16'd40);
        @(posedge clk); #1;
        check(busy == 1'b1 && own, "H: a start queued mid-poll reads busy at once");
        xfer_wait;
        $display("  H: result %0d rx %h latch %0d (expect 0, ff, 0)", result, rx_byte, wio.latch);
        check(result == 0 && rx_byte == 8'hff, "H: queued card byte ran after the poll, /ACK seen");
        $display("  H2: queued card select -> first clock %0.0f ns (the poller's own select waits 21 us)", card_gap);
        check(card_gap >= 20000, "H2: a select queued behind a poll still gets >= 20 us before the first clock");
        xfer_go(8'h52, 16'd40); xfer_wait;
        check(result == 0 && rx_byte == 8'h77, "H: next card byte fine");
        wreg(8'hff); clrl;

        // I (2026-11-29, session 16): multi-frame card reads, as the reader does at a
        //    credit's start. Each frame packet ends with a byte sent with timeout 0 (no
        //    /ACK wait), then the HPS raises /SEL at once -- but the card still pulses
        //    /ACK after that last byte (psx-spx: non-Sony cards send more bytes after
        //    the end flag; tb_s573_wio_port C), 5..60 us later, after /SEL is high.
        //    A real frame holds /SEL for ~20 ms (140 bytes, each an HPS round trip;
        //    session 16: x16 in ~0.35 s), longer than the 1 ms poll period, so a poll
        //    is always waiting when /SEL rises -- here 1.2 ms of "HPS think time"
        //    inside each frame stands in for the 135 bytes left out. The gap to the
        //    next frame is swept 20 us..1 ms. No poll may fail at the end of a frame
        //    (the poll's /SEL right after the card's: a deaf pad; or the trailing
        //    /ACK), the pad must stay connected, and it must still be read in the
        //    longer gaps (buttons held, not starved).
        begin : frames
            integer fr, k, f0, p0i, gap;
            f0 = pad_fails; p0i = polls1;
            i_on = 1;
            for (fr = 0; fr < 48; fr = fr + 1) begin
                card_ack_dly = 5000 + ((fr * 7331) % 55000);
                wreg(8'hfb);
                c_out = 8'h00;
                xfer_go(8'h81, 16'd40); xfer_wait;
                for (k = 0; k < 4; k = k + 1) begin xfer_go(8'h00, 16'd40); xfer_wait; end
                #(1_200_000);                              // the rest of the frame
                xfer_go(8'h00, 16'd0); xfer_wait;          // the end byte: no /ACK wait
                wreg(8'hff);                               // deselect straight away
                clrl;
                gap = 20 + ((fr * 211) % 1000);            // the HPS's gap to the next frame, us
                #(gap * 1000);
                clrl;
            end
            card_ack_dly = 12000;
            i_on = 0;
            $display("  I: 48 card frames with a trailing /ACK, polls waiting: %0d failed polls, %0d good, conn %b",
                     pad_fails - f0, polls1 - p0i, conn);
            check(pad_fails == f0, "I: no pad poll fails around the end of a card frame");
            check(conn[0] == 1'b1 && i_drops == 0, "I: the pad stays connected through a multi-frame card read");
            $display("  I: pad dropped out %0d times during the reads", i_drops);
            check(polls1 - p0i >= 10, "I: the pad is still read in the gaps between frames");
            $display("  I: shortest /SEL-high a poll's select followed a card packet by: %0.0f ns",
                     min_sel1_hi_after_card);
            check(min_sel1_hi_after_card >= 100000, "I: /SEL high >= 100 us between a card packet and a poll");
            #(5_000_000);
        end

        // F: unplug
        p1_present = 0;
        #(6_000_000);
        check(conn[0] == 1'b0 && btn1 == 16'd0 && id1 == 8'd0, "F: unplugged pad -> disconnected, buttons 0");

        $display("  clash cycles (card engine running while the poller owned the cable): %0d", clash);
        $display("  hold raised while the card side was busy or selected: %0d cycles", hold_bad);
        check(hold_bad == 0, "hold (the /ACK mask) never goes up during a card packet");
        check(clash == 0, "the card engine never runs while the poller owns the cable");

        if (fails) $display("RESULT: FAIL (s573_snac_pad, %0d of %0d checks)", fails, checks);
        else       $display("RESULT: PASS (s573_snac_pad, %0d checks)", checks);
        $finish;
    end
    initial begin #(300_000_000); $display("RESULT: FAIL (s573_snac_pad, timeout)"); $finish; end
endmodule
