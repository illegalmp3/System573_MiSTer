`timescale 1ns/1ps
// tb_x76f100_datasheet.v - the Xicor X76F100 data sheet (REV 1.0 6/22/00) rules
// that MAME does not have: illegal command -> no ACK; ACK polling NAKs during
// the nonvolatile write cycle; a write needs exactly 8 bytes and a STOP;
// sequential reads wrap from the last sector to the first.
// RED: `make X76_MAME_RULES=1 x76f100_datasheet` (MAME's x76f100.cpp rules).
// Derived from tb_x76f100.v, which acts as the System 573 BIOS bit-banging the
// security cartridge: drive RST for the response-to-reset, then run the
// I2C-like start / command / password / ack / read|write sequences.
//
// SDA is split into the host-driven level (sda_m -> dut.sda_i) and the
// device-driven level (dut.sda_o), exactly as the 573 ASIC wires IO0.
module tb_x76f100_datasheet;
    localparam [63:0] READ_PASSWORD  = 64'h0102_0304_0506_0708;
    localparam [63:0] WRITE_PASSWORD = 64'h1112_1314_1516_1718;
    localparam integer TWC = 400;   // a short write cycle for the bench

    reg  clk = 0, rst = 1;
    reg  cs = 1, sec_rst = 0, scl = 0, sda_m = 1;
    wire sda_o;
    integer errors = 0;

    // MAME-timed sequence (one 0x55, no ACK polling): no write-cycle busy time.
    // tb_x76f100_datasheet checks the busy time and ACK polling.
    x76f100 #(.READ_PASSWORD(READ_PASSWORD), .WRITE_PASSWORD(WRITE_PASSWORD), .TWC_CLKS(TWC)) dut (
        .clk(clk), .rst(rst), .cs(cs), .sec_rst(sec_rst),
        .scl(scl), .sda_i(sda_m), .sda_o(sda_o)
    );

    always #5 clk = ~clk;
    task tk; begin repeat (3) @(posedge clk); end endtask

    function [7:0] pwbyte(input [63:0] pw, input integer i);
        pwbyte = pw[8*(7-i) +: 8];
    endfunction

    // ---- I2C-like master primitives ----
    task i2c_start; begin
        scl = 0; tk; sda_m = 1; tk; scl = 1; tk; sda_m = 0; tk; scl = 0; tk;
    end endtask

    task i2c_stop; begin
        scl = 0; tk; sda_m = 0; tk; scl = 1; tk; sda_m = 1; tk;
    end endtask

    // Send one byte MSB-first; return the device ACK bit (0 = ack).
    task send_byte(input [7:0] d, output ack);
        integer i;
        begin
            for (i = 7; i >= 0; i = i - 1) begin
                scl = 0; tk; sda_m = d[i]; tk; scl = 1; tk;
            end
            scl = 0; tk; sda_m = 1; tk; scl = 1; tk; // 9th clock: read ack
            ack = sda_o;
            scl = 0; tk;
        end
    endtask

    // Read one byte MSB-first; send ack_bit on the 9th clock (0 = ack/continue).
    task read_byte(input ack_bit, output [7:0] d);
        integer i;
        begin
            d = 8'h00;
            for (i = 7; i >= 0; i = i - 1) begin
                scl = 0; tk; sda_m = 1; tk; scl = 1; tk;
                d[i] = sda_o;
            end
            scl = 0; tk; sda_m = ack_bit; tk; scl = 1; tk; // 9th clock: master ack
            scl = 0; tk; sda_m = 1;
        end
    endtask

    // Read one response-to-reset byte: LSB-first, sampled on falling SCL.
    task read_rtr_byte(output [7:0] d);
        integer i;
        begin
            d = 8'h00;
            for (i = 0; i < 8; i = i + 1) begin
                scl = 1; tk; scl = 0; tk;
                d[i] = sda_o;
            end
        end
    endtask

    // Authenticate then run the appropriate transfer. cmd picks read/write+block.
    task authenticate(input [7:0] cmd, input [63:0] pw, output ack);
        integer i; reg a;
        begin
            send_byte(cmd, a);
            for (i = 0; i < 8; i = i + 1) send_byte(pwbyte(pw, i), a);
            send_byte(8'h55, ack); // verify; ack reflects accept(0)/reject(1)
        end
    endtask

    task check8(input [7:0] got, input [7:0] exp, input [127:0] what);
        begin
            if (got !== exp) begin
                $display("FAIL: %0s = %02h (expected %02h)", what, got, exp);
                errors = errors + 1;
            end
        end
    endtask


    integer i, polls;
    reg [7:0] d;
    reg       ack;
    task poll55(output integer n); reg a; begin
        n = 0; a = 1;
        while (a && n < 50) begin i2c_start; send_byte(8'h55, a); n = n + 1; end
    end endtask
    task auth_poll(input [7:0] cmd, input [63:0] pw, output ack); integer k; reg a; integer n; begin
        send_byte(cmd, a);
        for (k = 0; k < 8; k = k + 1) send_byte(pwbyte(pw, k), a);
        poll55(n); ack = (n >= 50); polls = n;
    end endtask
    task write_sector(input [7:0] cmd, input integer nbytes, input [7:0] base); integer k; reg a; begin
        i2c_start; auth_poll(cmd, WRITE_PASSWORD, a);
        for (k = 0; k < nbytes; k = k + 1) send_byte(base + k[7:0], a);
        i2c_stop; repeat (TWC + 50) @(posedge clk);
    end endtask
    task read_first(input [7:0] cmd, output [7:0] b); reg a; begin
        i2c_start; auth_poll(cmd, READ_PASSWORD, a);
        read_byte(1'b1, b); i2c_stop;
    end endtask

    initial begin
        repeat (4) @(posedge clk); @(negedge clk); rst = 0; tk;
        cs = 0; tk;

        // 1. illegal command (0xA0: bits 6:5 = 01) -> no ACK
        i2c_start; send_byte(8'ha0, ack); i2c_stop;
        if (ack !== 1'b1) begin $display("FAIL: illegal command 0xA0 was ACKed"); errors = errors + 1; end

        // 2. password -> write cycle: the first 0x55 poll is NAKed, a later one ACKs
        i2c_start; send_byte(8'h81, ack);
        for (i = 0; i < 8; i = i + 1) send_byte(pwbyte(READ_PASSWORD, i), ack);
        send_byte(8'h55, ack);
        if (ack !== 1'b1) begin $display("FAIL: 0x55 ACKed during the write cycle"); errors = errors + 1; end
        poll55(polls);
        if (polls >= 50) begin $display("FAIL: password never ACKed by polling"); errors = errors + 1; end
        i2c_stop;

        // 3. 8 bytes + STOP writes sector 1; 9 bytes or 7 bytes leave it unchanged
        write_sector(8'h82, 8, 8'h40);
        read_first(8'h83, d); if (d !== 8'h40) begin $display("FAIL: 8-byte write not committed (%02h)", d); errors = errors + 1; end
        write_sector(8'h82, 9, 8'h60);
        read_first(8'h83, d); if (d !== 8'h40) begin $display("FAIL: 9-byte write changed the sector (%02h)", d); errors = errors + 1; end
        write_sector(8'h82, 7, 8'h70);
        read_first(8'h83, d); if (d !== 8'h40) begin $display("FAIL: 7-byte write changed the sector (%02h)", d); errors = errors + 1; end

        // 4. reading on from the last sector (13) wraps to sector 0
        write_sector(8'h80, 8, 8'h10);        // sector 0 = 10 11 12 ...
        i2c_start; auth_poll(8'h9b, READ_PASSWORD, ack);   // sector 13 (0x80 | 13<<1 | 1)
        for (i = 0; i < 8; i = i + 1) read_byte(1'b0, d);  // sector 13
        read_byte(1'b1, d); i2c_stop;
        if (d !== 8'h10) begin $display("FAIL: read past the last sector gave %02h, not sector 0's 10", d); errors = errors + 1; end

        if (errors == 0) $display("RESULT: PASS"); else $display("RESULT: FAIL (%0d errors)", errors);
        $finish;
    end
endmodule
