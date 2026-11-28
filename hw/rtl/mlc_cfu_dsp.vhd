-- ================================================================================ --
-- Mini Link Controller - Q15 DSP custom instructions for the NEORV32 CFU slot       --
-- -------------------------------------------------------------------------------- --
-- Replaces the example CFU (neorv32_cpu_alu_cfu.vhd from the NEORV32 repository):    --
-- same entity name and ports, compiled into library neorv32 instead of the original.  --
--                                                                                    --
-- Packed operands: a 32-bit register holds two Q15 values, low half first.            --
--   complex: lo = real, hi = imaginary      FIR: lo = element k, hi = element k+1     --
--                                                                                    --
-- R-type, CUSTOM-0 (opcode 0001011), funct7 = 0                                      --
--   funct3 000  cmul  rd = W * b         rs1 = b (re, im), rs2 = W (c, s)            --
--                     W = c - j s:  re = rnd(c*br + s*bi), im = rnd(c*bi - s*br)      --
--   funct3 001  hadd  rd = (rs1 + rs2) / 2   per lane, round-half-to-even            --
--   funct3 010  hsub  rd = (rs1 - rs2) / 2   per lane, round-half-to-even            --
-- R4-type, CUSTOM-1 (opcode 0101011), funct2 = 0                                     --
--   funct3 000  dmac  rd = rs3 + lo(rs1)*lo(rs2) + hi(rs1)*hi(rs2)  (32-bit wrap)     --
--                                                                                    --
-- rnd(p) = (p + 2^14) >> 15 (arithmetic), every lane result saturated to Q15.         --
-- The bit-exact C model is fw/src/dsp/mlc_xdsp.h; the firmware checks the hardware     --
-- against it with random and corner-case operands (console key 'd').                 --
--                                                                                    --
-- Pipeline: start -> operands registered -> 4 products registered (DSP48) -> result. --
-- valid_o rises 3 cycles after start_i.                                              --
-- ================================================================================ --

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library neorv32;
use neorv32.neorv32_package.all;

entity neorv32_cpu_alu_cfu is
  port (
    clk_i    : in  std_ulogic;
    rstn_i   : in  std_ulogic;
    start_i  : in  std_ulogic;
    inst_i   : in  std_ulogic_vector(31 downto 0);
    rs1_i    : in  std_ulogic_vector(31 downto 0);
    rs2_i    : in  std_ulogic_vector(31 downto 0);
    rs3_i    : in  std_ulogic_vector(31 downto 0);
    result_o : out std_ulogic_vector(31 downto 0);
    valid_o  : out std_ulogic
  );
end entity;

architecture mlc_dsp_rtl of neorv32_cpu_alu_cfu is

  constant opcode_custom0_c : std_ulogic_vector(6 downto 0) := "0001011";
  constant opcode_custom1_c : std_ulogic_vector(6 downto 0) := "0101011";

  type op_t is (OP_CMUL, OP_HADD, OP_HSUB, OP_DMAC, OP_NONE);

  signal op_dec : op_t;
  signal op1, op2, op3 : op_t;                 -- operation per pipeline stage

  -- stage 1: operands
  signal a_lo, a_hi, b_lo, b_hi : signed(15 downto 0);
  signal acc1 : signed(31 downto 0);
  -- stage 2: products and lane sums
  signal p0, p1, p2, p3 : signed(31 downto 0);
  signal s_lo, s_hi     : signed(16 downto 0);
  signal acc2           : signed(31 downto 0);
  -- stage 3: result
  signal res            : std_ulogic_vector(31 downto 0);
  signal done           : std_ulogic_vector(2 downto 0);

  -- Saturation is written as explicit sign-bit checks (no integer compares), so every tool -
  -- Vivado, GHDL simulation and the GHDL-to-Verilog netlist used in the SoC simulation - builds
  -- the same logic.

  -- (p + 2^14) >> 15, saturated to Q15. p is a sum of two Q15 products: |p| <= 2^31, so t fits
  -- in 33 bits and the shifted value t(32..15) fits in 16 bits exactly when t(32) = t(31) = t(30).
  function rnd_sat(p : signed(32 downto 0)) return signed is
    variable t : signed(32 downto 0);
    variable y : signed(15 downto 0);
  begin
    t := p + to_signed(16384, 33);
    if (t(32) = t(31)) and (t(31) = t(30)) then
      y := t(30 downto 15);
    elsif t(32) = '0' then
      y := "0111111111111111";
    else
      y := "1000000000000000";
    end if;
    return y;
  end function;

  -- x / 2 for a 17-bit lane sum, round half to even, saturated to Q15.
  -- r = x >> 1 fits 16 bits; +1 on an odd tie can only overflow 32767 -> 32768.
  function half_sat(x : signed(16 downto 0)) return signed is
    variable r : signed(16 downto 0);
    variable y : signed(15 downto 0);
  begin
    r := x(16) & x(16 downto 1);                 -- arithmetic shift right by one
    if (x(0) = '1') and (r(0) = '1') then
      r := r + 1;
    end if;
    if r(16) = r(15) then
      y := r(15 downto 0);
    elsif r(16) = '0' then
      y := "0111111111111111";
    else
      y := "1000000000000000";
    end if;
    return y;
  end function;

begin

  -- decode -------------------------------------------------------------------------------
  decode: process(inst_i)
  begin
    op_dec <= OP_NONE;
    if (inst_i(6 downto 0) = opcode_custom0_c) and (inst_i(31 downto 25) = "0000000") then
      case inst_i(14 downto 12) is
        when "000"  => op_dec <= OP_CMUL;
        when "001"  => op_dec <= OP_HADD;
        when "010"  => op_dec <= OP_HSUB;
        when others => op_dec <= OP_NONE;
      end case;
    elsif (inst_i(6 downto 0) = opcode_custom1_c) and (inst_i(26 downto 25) = "00") and
          (inst_i(14 downto 12) = "000") then
      op_dec <= OP_DMAC;
    end if;
  end process;

  -- datapath -----------------------------------------------------------------------------
  pipe: process(rstn_i, clk_i)
  begin
    if (rstn_i = '0') then
      done <= (others => '0');
      op1 <= OP_NONE; op2 <= OP_NONE; op3 <= OP_NONE;
      a_lo <= (others => '0'); a_hi <= (others => '0');
      b_lo <= (others => '0'); b_hi <= (others => '0');
      acc1 <= (others => '0'); acc2 <= (others => '0');
      p0 <= (others => '0'); p1 <= (others => '0'); p2 <= (others => '0'); p3 <= (others => '0');
      s_lo <= (others => '0'); s_hi <= (others => '0');
      res <= (others => '0');
    elsif rising_edge(clk_i) then
      -- stage 1: capture operands
      done(0) <= '0';
      if (start_i = '1') then
        op1  <= op_dec;
        a_lo <= signed(rs1_i(15 downto 0));
        a_hi <= signed(rs1_i(31 downto 16));
        b_lo <= signed(rs2_i(15 downto 0));
        b_hi <= signed(rs2_i(31 downto 16));
        acc1 <= signed(rs3_i);
        if (op_dec /= OP_NONE) then
          done(0) <= '1';
        end if;
      end if;

      -- stage 2: four 16x16 products (DSP48) and the two lane sums
      done(1) <= done(0);
      op2  <= op1;
      acc2 <= acc1;
      p0   <= b_lo * a_lo;                     -- c*br  | h0*x0
      p1   <= b_hi * a_hi;                     -- s*bi  | h1*x1
      p2   <= b_lo * a_hi;                     -- c*bi
      p3   <= b_hi * a_lo;                     -- s*br
      if (op1 = OP_HSUB) then
        s_lo <= resize(a_lo, 17) - resize(b_lo, 17);
        s_hi <= resize(a_hi, 17) - resize(b_hi, 17);
      else
        s_lo <= resize(a_lo, 17) + resize(b_lo, 17);
        s_hi <= resize(a_hi, 17) + resize(b_hi, 17);
      end if;

      -- stage 3: combine
      done(2) <= done(1);
      op3 <= op2;
      case op2 is
        when OP_CMUL =>
          res <= std_ulogic_vector(rnd_sat(resize(p2, 33) - resize(p3, 33)) &
                                   rnd_sat(resize(p0, 33) + resize(p1, 33)));
        when OP_HADD | OP_HSUB =>
          res <= std_ulogic_vector(half_sat(s_hi) & half_sat(s_lo));
        when OP_DMAC =>
          res <= std_ulogic_vector(acc2 + p0 + p1);   -- numeric_std "+" wraps at 32 bits
        when others =>
          res <= (others => '0');
      end case;
    end if;
  end process;

  -- response: hold valid until the next start (the CPU samples it once) -----------------
  result_o <= res;
  valid_o  <= done(2) when (op_dec /= OP_NONE) else '0';

end architecture;
