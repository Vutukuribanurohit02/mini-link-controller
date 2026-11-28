-- -----------------------------------------------------------------------------
-- neorv32_mlc.vhd — NEORV32 configuration for the Mini Link Controller.
-- Flat std_ulogic ports only (no records), so the same entity can be:
--   * instantiated from SystemVerilog in Vivado (mixed-language), and
--   * converted to Verilog with `ghdl synth` for full-system simulation in Icarus.
--
-- CPU : rv32imc + Zicsr/Zifencei + Zicntr (cycle/instret counters for DSP timing)
-- Mem : 64 KB IMEM @ 0x00000000, 64 KB DMEM @ 0x80000000
-- IO  : CLINT (FreeRTOS tick), UART0 (console + bootloader), 8 GPIO (LEDs),
--       XBUS -> xbus2apb_bridge -> UART v2 @ 0xF0000000, UART v2 irq -> mei
-- BOOT_MODE: 0 = UART bootloader (hardware), 2 = run IMEM image (simulation)
-- -----------------------------------------------------------------------------
library ieee;
use ieee.std_logic_1164.all;

library neorv32;

entity neorv32_mlc is
  generic (
    CLOCK_FREQUENCY : natural := 100_000_000;
    BOOT_MODE       : natural := 0;
    IMEM_BYTES      : natural := 64*1024;
    DMEM_BYTES      : natural := 64*1024
  );
  port (
    clk_i      : in  std_ulogic;
    rstn_i     : in  std_ulogic;
    -- console UART0
    uart0_txd_o : out std_ulogic;
    uart0_rxd_i : in  std_ulogic;
    -- GPIO
    gpio_o     : out std_ulogic_vector(7 downto 0);
    -- external bus (to xbus2apb_bridge)
    xbus_adr_o : out std_ulogic_vector(31 downto 0);
    xbus_dat_o : out std_ulogic_vector(31 downto 0);
    xbus_we_o  : out std_ulogic;
    xbus_sel_o : out std_ulogic_vector(3 downto 0);
    xbus_stb_o : out std_ulogic;
    xbus_cyc_o : out std_ulogic;
    xbus_dat_i : in  std_ulogic_vector(31 downto 0);
    xbus_ack_i : in  std_ulogic;
    xbus_err_i : in  std_ulogic;
    -- machine external interrupt (UART v2 irq)
    irq_mei_i  : in  std_ulogic
  );
end entity;

architecture rtl of neorv32_mlc is
  signal gpio_out : std_ulogic_vector(31 downto 0);
begin

  core: entity neorv32.neorv32_top
  generic map (
    CLOCK_FREQUENCY   => CLOCK_FREQUENCY,
    BOOT_MODE_SELECT  => BOOT_MODE,
    RISCV_ISA_C       => true,
    RISCV_ISA_M       => true,
    RISCV_ISA_Zicntr  => true,
    CPU_FAST_MUL_EN   => true,          -- DSP48 multiplier: matters for Q15 DSP
    CPU_FAST_SHIFT_EN => true,
    RISCV_ISA_Xcfu    => true,          -- Q15 DSP custom instructions (hw/rtl/mlc_cfu_dsp.vhd)
    IMEM_EN           => true,
    IMEM_SIZE         => IMEM_BYTES,
    DMEM_EN           => true,
    DMEM_SIZE         => DMEM_BYTES,
    XBUS_EN           => true,
    XBUS_TIMEOUT      => 256,           -- bus error instead of a hang if the bridge never answers
    IO_GPIO_NUM       => 8,
    IO_CLINT_EN       => true,
    IO_UART0_EN       => true,
    IO_UART0_RX_FIFO  => 16,
    IO_UART0_TX_FIFO  => 16
  )
  port map (
    clk_i       => clk_i,
    rstn_i      => rstn_i,
    xbus_adr_o  => xbus_adr_o,
    xbus_dat_o  => xbus_dat_o,
    xbus_cti_o  => open,
    xbus_tag_o  => open,
    xbus_we_o   => xbus_we_o,
    xbus_sel_o  => xbus_sel_o,
    xbus_stb_o  => xbus_stb_o,
    xbus_cyc_o  => xbus_cyc_o,
    xbus_dat_i  => xbus_dat_i,
    xbus_ack_i  => xbus_ack_i,
    xbus_err_i  => xbus_err_i,
    gpio_o      => gpio_out,
    uart0_txd_o => uart0_txd_o,
    uart0_rxd_i => uart0_rxd_i,
    irq_mei_i   => irq_mei_i
  );

  gpio_o <= gpio_out(7 downto 0);

end architecture;
