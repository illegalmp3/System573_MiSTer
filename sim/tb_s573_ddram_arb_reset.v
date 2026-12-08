`timescale 1ns/1ps
// Testbench: s573_ddram_arb across CORE RESETS taken in the middle of traffic.
//
// What the hardware does (emu.sv): the arbiter's rst is the core `reset` (OSD
// Reset, a download, ...), and so are its DIO clients' (k573dio, the emu.sv
// PCM-ring read mux). The PSX DDR master (psx/rtl/ddram.sv) has NO reset at all,
// and the DDR3 port behind the arbiter is never reset either -- so at the moment
// `reset` asserts or releases there can be PSX read beats in flight, a PSX write
// burst half-issued, or a DIO op on the bus or waiting for its beat.
//
// Hardware evidence (ddrsbm, session-00052, 2026-12-07): an OSD Reset taken
// while an MP3 song was streaming (PCM-ring reads in flight) was followed by a
// DIO RAM boot test with dropped posted writes (k573dio wfifo OVERFLOWED) and the
// CPU waiting on DIO reads 96 % of the time, and the game reported 22G/22H/22J
// BAD. The resets taken with the DIO idle were clean.
//
// The parties:
//   * DDR slave and PSX master: NEVER reset (as in hardware); the PSX master
//     keeps issuing read bursts and write bursts (with WE gaps) throughout;
//   * the arbiter's rst and the DIO client's reset: random pulses, SHORT (1-2
//     clk_1x cycles) and LONG (10-40), landing anywhere in the traffic;
//   * the DIO client: on reset it drops its request on the spot, as k573dio and
//     the read mux do, then resumes; like k573dio it does NOT wait for a stale
//     ack to fall before its next request. An interrupted write is re-issued
//     with the same address/data (so the shadow stays exact whether or not the
//     interrupted one landed).
//
// Checks (any one is a FAIL):
//   M1  a DIO command accepted by the slave while a PSX read beat is still
//       outstanding or a PSX write burst is half-done (the arbiter's whole
//       routing argument rests on this never happening);
//   M2  the PSX side receiving a beat it did not ask for, or wrong data;
//   M3  a DIO read returning anything but its shadow (a stale ack, a misrouted
//       PSX beat);
//   M4  after the resets stop: every PSX beat returned, every DIO word reads back
//       its shadow, and nothing deadlocked.
//
// RED on the pre-fix RTL (resets cleared rd_pend/wr_rem/dstate): M1 501, M2 266,
// M3 127, then a DIO lock-out timeout. Mutations, each RED: no abandon (a stale ack
// handed to a client re-requesting out of its reset), counters cleared by rst,
// dstate cleared by rst. Record: docs/2026-12-07-dio-ram-reset.md.
module tb_s573_ddram_arb_reset;
    reg clk2 = 0, clk1 = 0;
    always #5  clk2 = ~clk2;
    always #10 clk1 = ~clk1;

    integer errors = 0;
    integer m1 = 0, m2 = 0, m3 = 0;

    reg crst = 1;                 // the core reset (a clk_1x register, as emu.sv `reset`)

    // ---- DUT wires ----
    reg         busy = 0;
    wire [7:0]  ddr_burstcnt;
    wire [28:0] ddr_addr;
    reg  [63:0] ddr_dout = 0;
    reg         ddr_dout_ready = 0;
    wire        ddr_rd, ddr_we;
    wire [63:0] ddr_din;
    wire [7:0]  ddr_be;

    wire        psx_busy_w;
    reg  [7:0]  p_burst = 8'd1;
    reg  [28:0] p_addr = 0;
    wire [63:0] psx_dout_w;
    wire        psx_rdy_w;
    reg         p_rd = 0, p_we = 0;
    reg  [63:0] p_din = 0;

    reg         d_rd_req = 0, d_wr_req = 0;
    reg  [21:0] d_rd_addr = 0;
    wire [63:0] d_rd_data;
    wire        d_rd_ack, d_wr_ack;
    reg  [23:0] d_wr_addr = 0;
    reg  [15:0] d_wr_data = 0;

    s573_ddram_arb #(.DIO_BASE_BEAT(29'h0640_0000)) dut (
        .clk(clk2), .rst(crst),
        .ddr_busy(busy), .ddr_burstcnt(ddr_burstcnt), .ddr_addr(ddr_addr),
        .ddr_dout(ddr_dout), .ddr_dout_ready(ddr_dout_ready),
        .ddr_rd(ddr_rd), .ddr_din(ddr_din), .ddr_be(ddr_be), .ddr_we(ddr_we),
        .psx_busy(psx_busy_w), .psx_burstcnt(p_burst), .psx_addr(p_addr),
        .psx_dout(psx_dout_w), .psx_dout_ready(psx_rdy_w),
        .psx_rd(p_rd), .psx_din(p_din), .psx_be(8'hFF), .psx_we(p_we),
        .dio_rd_req(d_rd_req), .dio_rd_addr(d_rd_addr),
        .dio_rd_data(d_rd_data), .dio_rd_ack(d_rd_ack),
        .dio_wr_req(d_wr_req), .dio_wr_addr(d_wr_addr),
        .dio_wr_data(d_wr_data), .dio_wr_ack(d_wr_ack)
    );

    function [63:0] f64(input [28:0] a);
        f64 = {a ^ 29'h15A5A5A, 3'b010, a, 3'b101};
    endfunction

    // ---- backing stores (same maps as tb_s573_ddram_arb) ----
    reg [63:0] pmem [0:1023];
    reg [63:0] psh  [0:1023];
    reg [63:0] dmem [0:1023];
    reg [15:0] dsh  [0:4095];

    // ---- DDR slave model (clk2) -- NEVER reset ----
    reg [28:0] rq_addr [0:255];
    reg [7:0]  rq_wp = 0, rq_rp = 0;
    integer    resp_gap = 0;
    reg [7:0]  s_wrem = 0;
    reg [28:0] s_waddr = 0;
    integer    k, q;
    reg        psx_beat_pending;

    task slave_apply(input [28:0] a, input [63:0] d, input [7:0] be);
        integer j; reg [63:0] cur;
        begin
            if (a[28:20] == 9'h060)      cur = pmem[a[9:0]];
            else if (a[28:22] == 7'h19)  cur = dmem[{a[21], a[8:0]}];
            else begin
                errors = errors + 1; cur = 64'd0;
                if (errors <= 10) $display("FAIL: write to unmapped beat %07h", a);
            end
            for (j = 0; j < 8; j = j + 1)
                if (be[j]) cur[j*8 +: 8] = d[j*8 +: 8];
            if (a[28:20] == 9'h060)      pmem[a[9:0]] = cur;
            else if (a[28:22] == 7'h19)  dmem[{a[21], a[8:0]}] = cur;
        end
    endtask

    always @(posedge clk2) begin
        busy <= (($random & 31'h7fffffff) % 100) < 25;
        ddr_dout_ready <= 1'b0;
        // M1: a DIO command may only be accepted with the PSX side quiescent
        if ((ddr_rd || ddr_we) && !busy && ddr_addr[28:22] == 7'h19) begin
            psx_beat_pending = 1'b0;
            for (q = rq_rp; q != rq_wp; q = (q + 1) & 255)
                if (rq_addr[q][28:20] == 9'h060) psx_beat_pending = 1'b1;
            if (psx_beat_pending || s_wrem != 8'd0) begin
                m1 = m1 + 1;
                if (m1 <= 5)
                    $display("FAIL M1 @%0t: DIO %s accepted with %s", $time,
                             ddr_rd ? "read" : "write",
                             psx_beat_pending ? "PSX read beats outstanding" : "a PSX write burst half-done");
            end
        end
        if (ddr_rd && !busy) begin
            for (k = 0; k < ddr_burstcnt; k = k + 1) begin
                rq_addr[rq_wp] = ddr_addr + k[28:0];
                rq_wp = rq_wp + 8'd1;
            end
        end
        if (ddr_we && !busy) begin
            if (s_wrem == 8'd0) begin
                slave_apply(ddr_addr, ddr_din, ddr_be);
                s_waddr <= ddr_addr + 29'd1;
                s_wrem  <= ddr_burstcnt - 8'd1;
            end else begin
                slave_apply(s_waddr, ddr_din, ddr_be);
                s_waddr <= s_waddr + 29'd1;
                s_wrem  <= s_wrem - 8'd1;
            end
        end
        if (rq_wp != rq_rp) begin
            if (resp_gap == 0) begin
                if (rq_addr[rq_rp][28:20] == 9'h060)
                    ddr_dout <= pmem[rq_addr[rq_rp][9:0]];
                else
                    ddr_dout <= dmem[{rq_addr[rq_rp][21], rq_addr[rq_rp][8:0]}];
                ddr_dout_ready <= 1'b1;
                rq_rp    = rq_rp + 8'd1;
                // occasionally a long return latency (a busy f2sdram port), so a
                // short reset can open AND close while a beat is still owed
                resp_gap = ((($random & 31'h7fffffff) % 16) == 0)
                         ? 8 + (($random & 31'h7fffffff) % 40)
                         : ($random & 31'h7fffffff) % 4;
            end else
                resp_gap = resp_gap - 1;
        end
    end

    // ---- M2: psx read-response checker ----
    reg [63:0] expq [0:255];
    reg [7:0]  eq_wp = 0, eq_rp = 0;
    always @(posedge clk2) if (psx_rdy_w) begin
        if (eq_wp == eq_rp) begin
            m2 = m2 + 1;
            if (m2 <= 5) $display("FAIL M2 @%0t: unexpected psx_dout_ready", $time);
        end else begin
            if (psx_dout_w !== expq[eq_rp]) begin
                m2 = m2 + 1;
                if (m2 <= 5)
                    $display("FAIL M2 @%0t: psx beat = %016h expected %016h", $time, psx_dout_w, expq[eq_rp]);
            end
            eq_rp = eq_rp + 8'd1;
        end
    end

    // ---- psx master tasks (clk2) -- unaffected by the core reset ----
    task psx_read(input [8:0] idx, input integer n);
        integer j;
        begin
            while ((eq_wp - eq_rp) > 8'd24) @(posedge clk2);
            @(negedge clk2);
            p_addr  = 29'h0600_0000 + {20'd0, idx};
            p_burst = n[7:0];
            for (j = 0; j < n; j = j + 1) begin
                expq[eq_wp] = psh[idx + j];
                eq_wp = eq_wp + 8'd1;
            end
            p_rd = 1; #1;
            while (psx_busy_w) begin @(negedge clk2); #1; end
            @(posedge clk2);
            p_rd = 0;
        end
    endtask

    reg [31:0] pgen = 32'd0;
    task psx_write(input [8:0] idx, input integer n);
        integer j;
        begin
            while (eq_wp != eq_rp) @(posedge clk2);
            @(negedge clk2);
            pgen    = pgen + 32'd1;
            p_addr  = 29'h0600_0000 + {20'd0, idx};
            p_burst = n[7:0];
            for (j = 0; j < n; j = j + 1) begin
                p_din = f64(29'h0600_0000 + {20'd0, idx} + j[28:0]) ^ {pgen, ~pgen};
                p_we  = 1; #1;
                while (psx_busy_w) begin @(negedge clk2); #1; end
                @(posedge clk2);
                psh[idx + j] = p_din;
                if (j + 1 == n)
                    p_we = 0;
                else begin
                    if (($random & 3) == 0) begin
                        p_we = 0;
                        repeat (1 + ($random & 1)) @(negedge clk2);
                    end
                    @(negedge clk2);
                end
            end
        end
    endtask

    // ---- DIO client (clk1 FSM; drops its request on the core reset) ----
    localparam C_IDLE = 2'd0, C_REQ = 2'd1, C_DROP = 2'd2;
    reg [1:0]  cst = C_IDLE;
    reg        c_rd = 0;
    reg        redo = 0;          // an interrupted write to re-issue first
    reg        redo_rd = 0;       // an interrupted read: read the NEXT beat at once
                                  // (the PCM-ring reader resumes straight out of reset)
    reg        dio_run = 0;       // traffic enabled
    integer    dio_ops = 0;       // completed ops
    integer    dio_aborts = 0;    // ops cut off by a reset
    integer    stale_rd = 0;
    reg [23:0] nwa;
    reg [21:0] nba;
    reg [63:0] dexp;

    always @(posedge clk1) begin
        if (crst) begin
            // the reset drops the request on the spot (k573dio est/mem_*_req and
            // the emu.sv read mux dio_rd_busy are both reset); addresses/data hold
            if (cst == C_REQ) begin
                dio_aborts = dio_aborts + 1;
                if (!c_rd) redo <= 1'b1; else redo_rd <= 1'b1;
            end
            d_rd_req <= 1'b0; d_wr_req <= 1'b0;
            cst <= C_IDLE;
        end else case (cst)
            C_IDLE: if (dio_run || redo || redo_rd) begin
                if (redo) begin
                    c_rd <= 1'b0; d_wr_req <= 1'b1; redo <= 1'b0; cst <= C_REQ;
                end else if (redo_rd) begin
                    d_rd_addr <= {d_rd_addr[21], d_rd_addr[20:0] + 21'd1} & 22'h2001FF | (d_rd_addr[21] ? 22'h3FFE00 : 22'h0);
                    c_rd <= 1'b1; d_rd_req <= 1'b1; redo_rd <= 1'b0; cst <= C_REQ;
                end else if (($random & 3) != 0) begin
                    nwa = ($random & 24'h0007ff) | (($random & 1) ? 24'hFFF800 : 24'h0);
                    d_wr_addr <= nwa; d_wr_data <= $random & 16'hffff;
                    c_rd <= 1'b0; d_wr_req <= 1'b1; cst <= C_REQ;
                end else begin
                    nba = ($random & 22'h0001ff) | (($random & 1) ? 22'h3FFE00 : 22'h0);
                    d_rd_addr <= nba;
                    c_rd <= 1'b1; d_rd_req <= 1'b1; cst <= C_REQ;
                end
            end
            C_REQ: if (c_rd ? d_rd_ack : d_wr_ack) begin
                if (c_rd) begin
                    dexp = {dsh[{d_rd_addr[21], d_rd_addr[8:0], 2'd3}], dsh[{d_rd_addr[21], d_rd_addr[8:0], 2'd2}],
                            dsh[{d_rd_addr[21], d_rd_addr[8:0], 2'd1}], dsh[{d_rd_addr[21], d_rd_addr[8:0], 2'd0}]};
                    if (d_rd_data !== dexp) begin
                        m3 = m3 + 1;
                        if (m3 <= 5)
                            $display("FAIL M3 @%0t: dio beat[%06h] = %016h expected %016h",
                                     $time, d_rd_addr, d_rd_data, dexp);
                    end
                    d_rd_req <= 1'b0;
                end else begin
                    dsh[{d_wr_addr[23], d_wr_addr[10:0]}] = d_wr_data;
                    d_wr_req <= 1'b0;
                end
                dio_ops = dio_ops + 1;
                cst <= C_DROP;
            end
            C_DROP: if (!(c_rd ? d_rd_ack : d_wr_ack)) cst <= C_IDLE;
        endcase
    end

    // ---- core-reset pulse generator (clk1) ----
    reg     rst_run = 0;
    integer rst_pulses = 0, gap = 0, len = 0;
    always @(posedge clk1) begin
        if (len > 0) begin
            len = len - 1;
            if (len == 0) crst <= 1'b0;
        end else if (rst_run) begin
            if (gap > 0) gap = gap - 1;
            else begin
                crst <= 1'b1;
                rst_pulses = rst_pulses + 1;
                len = ($random & 1) ? 1 + ($random & 1) : 10 + (($random & 31'h7fffffff) % 31);
                gap = 20 + (($random & 31'h7fffffff) % 280);
            end
        end
    end

    // ---- traffic ----
    integer pi, fk;
    reg [8:0] ridx;
    reg psx_done = 0;

    // final-sweep DIO read through the DUT (clk1, plain 4-phase, no resets)
    task dio_read_chk(input [21:0] ba);
        reg [63:0] exp;
        begin
            @(negedge clk1); d_rd_addr = ba; d_rd_req = 1;
            @(posedge clk1); while (!d_rd_ack) @(posedge clk1);
            exp = {dsh[{ba[21], ba[8:0], 2'd3}], dsh[{ba[21], ba[8:0], 2'd2}],
                   dsh[{ba[21], ba[8:0], 2'd1}], dsh[{ba[21], ba[8:0], 2'd0}]};
            if (d_rd_data !== exp) begin
                errors = errors + 1;
                if (errors <= 10)
                    $display("FAIL M4: dio beat[%06h] = %016h expected %016h", ba, d_rd_data, exp);
            end
            @(negedge clk1); d_rd_req = 0;
            @(posedge clk1); while (d_rd_ack) @(posedge clk1);
        end
    endtask

    initial begin
        // every DIO word starts DISTINCT (not zero), so a beat delivered for
        // the wrong address or op can never match its shadow by accident
        for (k = 0; k < 4096; k = k + 1) dsh[k] = (k * 16'h9E37) ^ 16'h5A3C ^ (k >> 5);
        for (k = 0; k < 1024; k = k + 1) begin
            pmem[k] = f64(29'h0600_0000 + k[28:0]);
            psh[k]  = pmem[k];
            dmem[k] = {dsh[{k[9:0], 2'd3}], dsh[{k[9:0], 2'd2}], dsh[{k[9:0], 2'd1}], dsh[{k[9:0], 2'd0}]};
        end

        repeat (6) @(posedge clk1); crst = 0;
        repeat (4) @(posedge clk1);
        dio_run = 1; rst_run = 1;

        // psx side runs the whole time; resets land wherever they land
        for (pi = 0; pi < 6000; pi = pi + 1) begin
            ridx = $random & 9'h1ff;
            case ($random & 3)
                0: psx_read (ridx, 1 + ($random & 3));
                1: psx_read (ridx, 1);
                2: psx_write(ridx, 1 + ($random & 3));
                3: psx_write(ridx, 1);
            endcase
            if (($random & 7) == 0) repeat (1 + ($random & 7)) @(posedge clk2);
        end

        // stop the resets and the random DIO traffic, let everything settle
        rst_run = 0;
        while (crst || len > 0) @(posedge clk1);
        dio_run = 0;
        while (cst != C_IDLE || redo || redo_rd) @(posedge clk1);
        repeat (400) @(posedge clk2);
        if (eq_wp != eq_rp) begin
            errors = errors + 1;
            $display("FAIL M4: %0d psx read beats never returned", eq_wp - eq_rp);
        end

        // M4 sweep: every beat of both dio banks reads back its shadow
        for (fk = 0; fk < 512; fk = fk + 1) dio_read_chk(fk[21:0]);
        for (fk = 0; fk < 512; fk = fk + 1) dio_read_chk(22'h3FFE00 | fk[21:0]);

        // the run must actually have exercised what it claims to
        if (rst_pulses < 80 || dio_aborts < 50 || dio_ops < 800) begin
            errors = errors + 1;
            $display("FAIL: coverage -- %0d resets, %0d DIO ops cut off, %0d DIO ops done",
                     rst_pulses, dio_aborts, dio_ops);
        end
        $display("INFO: %0d core resets, %0d DIO ops cut off by one, %0d DIO ops completed",
                 rst_pulses, dio_aborts, dio_ops);
        $display("INFO: M1 %0d  M2 %0d  M3 %0d  M4 %0d", m1, m2, m3, errors);
        errors = errors + m1 + m2 + m3;
        if (errors == 0) $display("RESULT: PASS (s573_ddram_arb_reset)");
        else             $display("RESULT: FAIL (s573_ddram_arb_reset, %0d errors)", errors);
        $finish;
    end

    initial begin
        #40_000_000;
        $display("INFO: M1 %0d  M2 %0d  M3 %0d, %0d resets, %0d DIO ops, client state %0d",
                 m1, m2, m3, rst_pulses, dio_ops, cst);
        $display("RESULT: FAIL (timeout -- arbiter deadlock / DIO locked out?)");
        $finish;
    end
endmodule
