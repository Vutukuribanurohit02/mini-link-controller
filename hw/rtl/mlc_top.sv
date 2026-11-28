// -----------------------------------------------------------------------------
// mlc_top.sv — Nexys A7-100T top level for the Mini Link Controller.
//
//   CLK100MHZ ──► NEORV32 (neorv32_mlc) ── XBUS ──► xbus2apb_bridge ── APB3 ──► uart_apb (v2)
//                    │ UART0 ◄──► on-board USB-UART (console, bootloader)        │ tx/rx ◄──► Pmod JA1/JA2
//                    │ GPIO[7:0] ──► LED[7:0]                                    │ irq ──► NEORV32 mei
//
// Address map seen by firmware: UART v2 at 0xF000_0000 (anything outside IMEM/DMEM/IO goes
// to XBUS; the bridge decodes only the low ADDR_WIDTH bits, so the window repeats — firmware
// only uses the base address).
// -----------------------------------------------------------------------------
module mlc_top #(
    parameter int BOOT_MODE = 0           // 0 = bootloader (hardware), 2 = IMEM image (simulation)
) (
    input  logic       CLK100MHZ,
    input  logic       CPU_RESETN,        // active-low push button
    input  logic       UART_TXD_IN,       // from FT2232 (PC -> FPGA)
    output logic       UART_RXD_OUT,      // to FT2232   (FPGA -> PC)
    output logic [7:0] LED,
    output logic       JA1,               // link TX  -> STM32 RX (UART4 PA1 / D0)
    input  logic       JA2                // link RX  <- STM32 TX (UART4 PA0 / D1)
);
    localparam int UART_AW = 5;

    // ---------------- reset: async assert, sync de-assert ----------------
    logic [2:0] rst_sync;
    always_ff @(posedge CLK100MHZ or negedge CPU_RESETN)
        if (!CPU_RESETN) rst_sync <= '0;
        else             rst_sync <= {rst_sync[1:0], 1'b1};
    wire rstn = rst_sync[2];

    // ---------------- processor ----------------
    logic [31:0] xbus_adr, xbus_dat_w, xbus_dat_r;
    logic [3:0]  xbus_sel;
    logic        xbus_we, xbus_stb, xbus_cyc, xbus_ack, xbus_err;
    logic        uart_irq;

`ifdef MLC_GHDL_NETLIST
    // Simulation: neorv32_mlc is a GHDL-generated netlist with generics already applied
    neorv32_mlc u_cpu (
`else
    neorv32_mlc #(
        .CLOCK_FREQUENCY(100_000_000),
        .BOOT_MODE(BOOT_MODE)
    ) u_cpu (
`endif
        .clk_i      (CLK100MHZ),
        .rstn_i     (rstn),
        .uart0_txd_o(UART_RXD_OUT),
        .uart0_rxd_i(UART_TXD_IN),
        .gpio_o     (LED),
        .xbus_adr_o (xbus_adr),
        .xbus_dat_o (xbus_dat_w),
        .xbus_we_o  (xbus_we),
        .xbus_sel_o (xbus_sel),
        .xbus_stb_o (xbus_stb),
        .xbus_cyc_o (xbus_cyc),
        .xbus_dat_i (xbus_dat_r),
        .xbus_ack_i (xbus_ack),
        .xbus_err_i (xbus_err),
        .irq_mei_i  (uart_irq)
    );

    // ---------------- XBUS -> APB3 ----------------
    logic [UART_AW-1:0] paddr;
    logic        psel, penable, pwrite, pready;
    logic [31:0] pwdata, prdata;

    xbus2apb_bridge #(.AW(UART_AW)) u_bridge (
        .clk(CLK100MHZ), .rstn,
        .xbus_adr, .xbus_dat_w, .xbus_we, .xbus_sel, .xbus_stb, .xbus_cyc,
        .xbus_dat_r, .xbus_ack, .xbus_err,
        .paddr, .psel, .penable, .pwrite, .pwdata,
        .pstrb(), .pprot(),                 // APB3 completer: not used
        .prdata, .pready, .pslverr(1'b0)    // UART v2 has no PSLVERR
    );

    // ---------------- link UART (your Project 1, v2) ----------------
    uart_apb #(
        .ADDR_WIDTH(UART_AW),
        .FIFO_DEPTH(16),
        .DEFAULT_DIV(54)
    ) u_link_uart (
        .PCLK(CLK100MHZ), .PRESETn(rstn),
        .PADDR(paddr), .PWRITE(pwrite), .PSEL(psel), .PENABLE(penable),
        .PWDATA(pwdata), .PRDATA(prdata), .PREADY(pready),
        .tx(JA1), .rx(JA2), .irq(uart_irq)
    );
endmodule
