-- tb_sio1_uart.vhd - NVC bench for psx_patches/0036 (SIO1 as a working serial port).
--
-- Two entities:
--   tb_sio1_regs  uses only the register interface (no 0036 ports), so it
--                 elaborates on the pre-0036 stub too: that is the RED run. A
--                 DR write must clear SR.0/SR.2 and the byte must take one frame
--                 time at the programmed rate before SR.2 sets again.
--   tb_sio1_uart  the far end too (tx/rx ports, irq): the GREEN-only checks.
--
-- The port is programmed exactly as DrumMania 5th Mix's serial driver programs it
-- (game code 0x8009f958..0x8009f998, open at 115200 Bd): MODE = 0x4e (8N1, x16),
-- CTRL = 0x837, BAUD = 0x204cc0 / 115200 = 18. psx-spx: SIO1 bit time =
-- MAX((BR*factor) AND NOT 1, factor) = 288 cycles of 33.8688 MHz, so a 10-bit
-- frame is 2880 cycles.
--
-- Run: sim/nvc/run_sio1_uart.sh
library IEEE;
use IEEE.std_logic_1164.all;
use IEEE.numeric_std.all;

package tb_sio1_pkg is
   constant TCK        : time    := 10 ns;
   constant BIT_CYC    : integer := 288;
   constant FRAME_CYC  : integer := 10 * BIT_CYC;
end package;

---------------------------------------------------------------------------------
library IEEE;
use IEEE.std_logic_1164.all;
use IEEE.numeric_std.all;
use work.tb_sio1_pkg.all;

entity tb_sio1_regs is
end entity;

architecture sim of tb_sio1_regs is
   signal clk1x         : std_logic := '0';
   signal reset         : std_logic := '1';
   signal bus_addr      : unsigned(3 downto 0) := (others => '0');
   signal bus_dataWrite : std_logic_vector(31 downto 0) := (others => '0');
   signal bus_read      : std_logic := '0';
   signal bus_write     : std_logic := '0';
   signal bus_writeMask : std_logic_vector(3 downto 0) := (others => '0');
   signal bus_dataRead  : std_logic_vector(31 downto 0);
   signal ss_zero32     : std_logic_vector(31 downto 0) := (others => '0');
   signal done          : boolean := false;
begin
   uut : entity work.sio
      port map (
         clk1x => clk1x, ce => '1', reset => reset,
         bus_addr => bus_addr, bus_dataWrite => bus_dataWrite, bus_read => bus_read,
         bus_write => bus_write, bus_writeMask => bus_writeMask, bus_dataRead => bus_dataRead,
         loading_savestate => '0', SS_reset => '0', SS_DataWrite => ss_zero32,
         SS_Adr => "000", SS_wren => '0', SS_rden => '0', SS_DataRead => open);

   clkgen : process
   begin
      while not done loop
         clk1x <= '0'; wait for TCK/2;
         clk1x <= '1'; wait for TCK/2;
      end loop;
      wait;
   end process;

   stim : process
      variable st     : std_logic_vector(31 downto 0);
      variable errors : integer := 0;
      variable t0, n  : integer;

      procedure wr (a : unsigned(3 downto 0); m : std_logic_vector(3 downto 0);
                    d : std_logic_vector(31 downto 0)) is
      begin
         wait until rising_edge(clk1x);
         bus_addr <= a; bus_writeMask <= m; bus_dataWrite <= d; bus_write <= '1';
         wait until rising_edge(clk1x);
         bus_write <= '0'; bus_writeMask <= "0000";
      end procedure;
      procedure rd (a : unsigned(3 downto 0); d : out std_logic_vector(31 downto 0)) is
      begin
         wait until rising_edge(clk1x);
         bus_addr <= a; bus_read <= '1';
         wait until rising_edge(clk1x);
         bus_read <= '0';
         wait until rising_edge(clk1x);
         d := bus_dataRead;
      end procedure;
      procedure check (c : boolean; m : string) is
      begin
         if c then report "  ok: " & m; else report "FAIL: " & m severity error; errors := errors + 1; end if;
      end procedure;
   begin
      wait for 4*TCK; wait until rising_edge(clk1x); reset <= '0';
      -- MODE 0x4e (+8, low half), CTRL 0x837 (+A = +8 high half), BAUD 18 (+E = +C high half)
      wr(x"8", "0011", x"0000004e");
      wr(x"8", "1100", x"08370000");
      wr(x"C", "1100", x"00120000");
      rd(x"4", st);
      report "SR after open = 0x" & to_hstring(st);
      check(st(0) = '1' and st(2) = '1', "TX ready and idle after open");
      check(st(7) = '1', "DSR (cassette presence, patch 0024) still reads 1");

      wr(x"0", "0001", x"00000055");
      rd(x"4", st);
      check(st(2) = '0', "SR.2 (TX idle) clears on a DR write");
      t0 := 0; n := 0;
      for i in 0 to 2 * FRAME_CYC loop
         rd(x"4", st);
         n := n + 3;
         if st(2) = '1' then t0 := n; exit; end if;
      end loop;
      report "SR.2 back after " & integer'image(t0) & " cycles (one 8N1 frame = " &
             integer'image(FRAME_CYC) & ")";
      check(t0 >= FRAME_CYC - BIT_CYC and t0 <= FRAME_CYC + BIT_CYC,
            "the byte takes one frame time at 115200 Bd (x16, BR 18)");

      if errors = 0 then report "RESULT: PASS (sio1_regs)";
      else report "RESULT: FAIL (sio1_regs)" severity error; end if;
      done <= true; wait;
   end process;
end architecture;

-- @@ far-end bench (needs patch 0036 ports)
---------------------------------------------------------------------------------
library IEEE;
use IEEE.std_logic_1164.all;
use IEEE.numeric_std.all;
use work.tb_sio1_pkg.all;

entity tb_sio1_uart is
end entity;

architecture sim of tb_sio1_uart is
   signal clk1x         : std_logic := '0';
   signal reset         : std_logic := '1';
   signal bus_addr      : unsigned(3 downto 0) := (others => '0');
   signal bus_dataWrite : std_logic_vector(31 downto 0) := (others => '0');
   signal bus_read      : std_logic := '0';
   signal bus_write     : std_logic := '0';
   signal bus_writeMask : std_logic_vector(3 downto 0) := (others => '0');
   signal bus_dataRead  : std_logic_vector(31 downto 0);
   signal ss_zero32     : std_logic_vector(31 downto 0) := (others => '0');
   signal done          : boolean := false;

   signal cts       : std_logic := '1';
   signal dtr, rts  : std_logic;
   signal tx_stb    : std_logic;
   signal tx_byte   : std_logic_vector(7 downto 0);
   signal rx_valid  : std_logic := '0';
   signal rx_byte   : std_logic_vector(7 downto 0) := x"00";
   signal rx_take   : std_logic;
   signal irq       : std_logic;

   signal cyc       : integer := 0;
   signal tx_count  : integer := 0;
   signal tx_last   : std_logic_vector(7 downto 0) := x"00";
   signal tx_at     : integer := 0;

   -- the far end's queue of bytes to send
   type t_q is array(0 to 15) of std_logic_vector(7 downto 0);
   signal q         : t_q := (others => x"00");
   signal q_len     : integer := 0;
   signal q_pos     : integer := 0;
   signal q_load    : boolean := false;
   signal q_new     : t_q;
   signal q_new_len : integer := 0;
begin
   uut : entity work.sio
      port map (
         clk1x => clk1x, ce => '1', reset => reset,
         bus_addr => bus_addr, bus_dataWrite => bus_dataWrite, bus_read => bus_read,
         bus_write => bus_write, bus_writeMask => bus_writeMask, bus_dataRead => bus_dataRead,
         cts_in => cts, dtr_out => dtr, rts_out => rts,
         tx_stb => tx_stb, tx_byte => tx_byte,
         rx_valid => rx_valid, rx_byte => rx_byte, rx_take => rx_take, irq => irq,
         loading_savestate => '0', SS_reset => '0', SS_DataWrite => ss_zero32,
         SS_Adr => "000", SS_wren => '0', SS_rden => '0', SS_DataRead => open);

   clkgen : process
   begin
      while not done loop
         clk1x <= '0'; wait for TCK/2;
         clk1x <= '1'; wait for TCK/2;
      end loop;
      wait;
   end process;

   far : process (clk1x)
   begin
      if rising_edge(clk1x) then
         cyc <= cyc + 1;
         if tx_stb = '1' then
            tx_count <= tx_count + 1; tx_last <= tx_byte; tx_at <= cyc;
         end if;
         if q_load then
            q <= q_new; q_len <= q_new_len; q_pos <= 0;
         elsif rx_take = '1' then
            q_pos <= q_pos + 1;
         end if;
      end if;
   end process;
   rx_valid <= '1' when q_pos < q_len and not q_load else '0';
   rx_byte  <= q(q_pos) when q_pos < 16 else x"00";

   stim : process
      variable st, d  : std_logic_vector(31 downto 0);
      variable errors : integer := 0;
      variable t0     : integer;

      procedure wr (a : unsigned(3 downto 0); m : std_logic_vector(3 downto 0);
                    dd : std_logic_vector(31 downto 0)) is
      begin
         wait until rising_edge(clk1x);
         bus_addr <= a; bus_writeMask <= m; bus_dataWrite <= dd; bus_write <= '1';
         wait until rising_edge(clk1x);
         bus_write <= '0'; bus_writeMask <= "0000";
      end procedure;
      procedure rd (a : unsigned(3 downto 0); dd : out std_logic_vector(31 downto 0)) is
      begin
         wait until rising_edge(clk1x);
         bus_addr <= a; bus_read <= '1';
         wait until rising_edge(clk1x);
         bus_read <= '0';
         wait until rising_edge(clk1x);
         dd := bus_dataRead;
      end procedure;
      procedure ctrl (v : std_logic_vector(15 downto 0)) is
      begin
         wr(x"8", "1100", v & x"0000");
      end procedure;
      procedure check (c : boolean; m : string) is
      begin
         if c then report "  ok: " & m; else report "FAIL: " & m severity error; errors := errors + 1; end if;
      end procedure;
      procedure send (b0, b1, b2, b3 : std_logic_vector(7 downto 0); n : integer) is
      begin
         wait until rising_edge(clk1x);
         q_new(0) <= b0; q_new(1) <= b1; q_new(2) <= b2; q_new(3) <= b3; q_new_len <= n;
         q_load <= true;
         wait until rising_edge(clk1x);
         q_load <= false;
      end procedure;
      procedure idle (n : integer) is
      begin
         for i in 1 to n loop wait until rising_edge(clk1x); end loop;
      end procedure;
   begin
      wait for 4*TCK; wait until rising_edge(clk1x); reset <= '0';
      wr(x"8", "0011", x"0000004e");
      ctrl(x"0837");
      wr(x"C", "1100", x"00120000");
      check(dtr = '1' and rts = '1', "DTR and RTS follow CR.1 / CR.5 (0x837)");

      ------------------------------------------------------------------ TX
      t0 := cyc;
      wr(x"0", "0001", x"000000a5");
      wr(x"0", "0001", x"0000005a");        -- a second byte behind the first
      idle(3 * FRAME_CYC);
      check(tx_count = 2, "two bytes left the port (got " & integer'image(tx_count) & ")");
      check(tx_last = x"5a", "the second byte is 0x5a, in order");
      report "two frames took " & integer'image(tx_at - t0) & " cycles";
      check(tx_at - t0 >= 2 * FRAME_CYC - BIT_CYC and tx_at - t0 <= 2 * FRAME_CYC + 2 * BIT_CYC,
            "back-to-back frames at 115200 Bd");

      ------------------------------------------------------------------ CTS gates TX
      cts <= '0';
      wr(x"0", "0001", x"00000011");
      idle(2 * FRAME_CYC);
      check(tx_count = 2, "CTS off: nothing is sent");
      rd(x"4", st);
      check(st(0) = '0' and st(2) = '0' and st(8) = '0', "CTS off: SR.0, SR.2, SR.8 read 0");
      cts <= '1';
      idle(2 * FRAME_CYC);
      check(tx_count = 3 and tx_last = x"11", "CTS back on: the held byte goes");

      ------------------------------------------------------------------ RX + IRQ
      rd(x"4", st);
      check(st(9) = '0' and irq = '0', "no IRQ yet (RXIEN on, FIFO empty, TXIEN off)");
      send(x"c0", x"01", x"02", x"c0", 4);
      idle(FRAME_CYC / 2);
      rd(x"4", st);
      check(st(1) = '0', "half a frame in: nothing received yet");
      idle(FRAME_CYC);
      rd(x"4", st);
      check(st(1) = '1', "after one frame: SR.1 (RX not empty)");
      check(st(9) = '1' and irq = '1', "RX IRQ (CR.11, level 1)");
      idle(4 * FRAME_CYC);
      rd(x"0", d);
      report "DR read = 0x" & to_hstring(d);
      check(d(7 downto 0) = x"c0", "oldest byte first (0xc0)");
      check(d(15 downto 8) = x"01" and d(23 downto 16) = x"02" and d(31 downto 24) = x"c0",
            "bits 8-31 preview the next three");
      rd(x"0", d); check(d(7 downto 0) = x"01", "then 0x01");
      rd(x"0", d); check(d(7 downto 0) = x"02", "then 0x02");
      ctrl(x"0837");                        -- ack (bit 4) with data still in the FIFO
      idle(2);
      rd(x"4", st);
      check(st(9) = '1', "ack with a byte still waiting: the IRQ re-raises");
      rd(x"0", d); check(d(7 downto 0) = x"c0", "last byte 0xc0");
      ctrl(x"0837");
      idle(2);
      rd(x"4", st);
      check(st(1) = '0' and st(9) = '0' and irq = '0', "FIFO empty and acked: IRQ clear");
      rd(x"0", d); check(d(7 downto 0) = x"c0", "empty read 1: the last byte again");
      rd(x"0", d); check(d(7 downto 0) = x"c0", "empty read 2: the last byte again");
      rd(x"0", d); check(d(7 downto 0) = x"00", "empty read 3: 00");

      ------------------------------------------------------------------ overrun
      ctrl(x"0027");                        -- RXIEN off
      for k in 0 to 2 loop
         send(x"10", x"11", x"12", x"13", 4);
         idle(5 * FRAME_CYC);
      end loop;                             -- 12 bytes into an 8-deep FIFO
      rd(x"4", st);
      check(st(4) = '1', "more than 8 bytes: SR.4 overrun");
      rd(x"0", d); check(d(7 downto 0) = x"10", "the first byte is still the oldest");
      ctrl(x"0037");                        -- ack
      rd(x"4", st);
      check(st(4) = '0', "ack clears SR.4");
      ctrl(x"0033");                        -- RXEN off clears the FIFO
      rd(x"4", st);
      check(st(1) = '0', "RXEN off empties the FIFO");
      send(x"77", x"00", x"00", x"00", 1);
      idle(2 * FRAME_CYC);
      rd(x"4", st);
      check(st(1) = '0', "a byte arriving with RXEN off is lost");

      ------------------------------------------------------------------ TX IRQ
      ctrl(x"0437");                        -- TXIEN, transmitter idle
      idle(2);
      check(irq = '1', "TX IRQ when TXIEN and the transmitter is ready");
      ctrl(x"0027");
      ctrl(x"0037");
      idle(2);
      check(irq = '0', "TXIEN off + ack: IRQ clear");

      ------------------------------------------------------------------ reset keeps DSR
      ctrl(x"0040");                        -- CR.6 reset
      rd(x"4", st);
      check(st(7) = '1', "CR.6 reset: DSR still 1 (patch 0024)");

      if errors = 0 then report "RESULT: PASS (sio1_uart)";
      else report "RESULT: FAIL (sio1_uart) errors=" & integer'image(errors) severity error; end if;
      done <= true; wait;
   end process;
end architecture;
