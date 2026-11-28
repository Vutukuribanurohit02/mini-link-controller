-- Self-checking testbench for the Q15 DSP CFU (hw/rtl/mlc_cfu_dsp.vhd).
-- Reads vectors produced from the C model (fw/tests/dsp/gen_cfu_vectors.c): op rs1 rs2 rs3 expected.
-- Drives each instruction like the NEORV32 ALU does (start pulse, operands held until valid) and
-- compares the result. Prints "CFU PASS" / "CFU FAIL".
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.textio.all;
use ieee.std_logic_textio.all;

library neorv32;

entity tb_cfu_dsp is
  generic (VECTORS : string := "cfu_vectors.txt");
end entity;

architecture sim of tb_cfu_dsp is
  signal clk, rstn, start, valid : std_ulogic := '0';
  signal inst, rs1, rs2, rs3, res : std_ulogic_vector(31 downto 0) := (others => '0');
  signal stop : boolean := false;

  -- instruction words: R-type CUSTOM-0 funct3 = op, R4-type CUSTOM-1 for dmac (rd/rs fields unused)
  function encode(op : natural) return std_ulogic_vector is
  begin
    case op is
      when 0 => return x"0000000B";
      when 1 => return x"0000100B";
      when 2 => return x"0000200B";
      when others => return x"0000002B";
    end case;
  end function;
begin
  clk <= not clk after 5 ns when not stop;

  dut: entity neorv32.neorv32_cpu_alu_cfu
    port map (clk_i => clk, rstn_i => rstn, start_i => start, inst_i => inst,
              rs1_i => rs1, rs2_i => rs2, rs3_i => rs3, result_o => res, valid_o => valid);

  stim: process
    file f : text open read_mode is VECTORS;
    variable l : line;
    variable op : integer;
    variable a, b, c, e : std_ulogic_vector(31 downto 0);
    variable n, bad, lat : natural := 0;
  begin
    rstn <= '0';
    wait for 20 ns;
    wait until rising_edge(clk);
    rstn <= '1';
    while not endfile(f) loop
      readline(f, l);
      read(l, op); hread(l, a); hread(l, b); hread(l, c); hread(l, e);
      inst <= encode(op); rs1 <= a; rs2 <= b; rs3 <= c;
      start <= '1';
      wait until rising_edge(clk);
      start <= '0';
      lat := 1;
      while valid /= '1' loop
        wait until rising_edge(clk);
        lat := lat + 1;
        assert lat < 10 report "no valid" severity failure;
      end loop;
      if res /= e then
        bad := bad + 1;
        if bad <= 10 then
          report "MISMATCH op " & integer'image(op) & " rs1 " & to_hstring(a) & " rs2 " & to_hstring(b) &
                 " rs3 " & to_hstring(c) & " got " & to_hstring(res) & " exp " & to_hstring(e);
        end if;
      end if;
      n := n + 1;
      inst <= x"00000033";            -- a non-CFU instruction between ops
      wait until rising_edge(clk);
    end loop;
    report "cfu: " & integer'image(n) & " vectors, " & integer'image(bad) & " mismatches, latency " &
           integer'image(lat) & " cycles";
    if bad = 0 and n > 0 then report "CFU PASS"; else report "CFU FAIL"; end if;
    stop <= true;
    wait;
  end process;
end architecture;
