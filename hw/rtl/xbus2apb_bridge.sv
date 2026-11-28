// -----------------------------------------------------------------------------
// xbus2apb_bridge.sv
// Bridges the NEORV32 external bus (XBUS, Wishbone-b4 style) to an APB4 completer.
//
// NEORV32 XBUS behaviour this bridge relies on (see neorv32_xbus.vhd):
//   * xbus_stb_o is a ONE-CYCLE pulse that starts an access (pipelined-Wishbone style);
//   * xbus_cyc_o stays high until the access is terminated by ack or err;
//   * if XBUS_TIMEOUT expires, the CPU drops cyc and the access is abandoned.
// So the request is latched on the stb pulse; the bridge must not wait for stb to stay high.
//
// APB: SETUP (psel=1, penable=0) -> ACCESS (penable=1) until pready -> respond.
// pslverr maps to xbus_err_i. Unused APB4 signals (pprot) are tied off; pstrb follows sel.
// One outstanding access at a time; adds 3 cycles minimum per access.
// -----------------------------------------------------------------------------
module xbus2apb_bridge #(
    parameter int unsigned AW = 12            // APB address bits decoded by the peripheral
) (
    input  logic        clk,
    input  logic        rstn,

    // XBUS (from neorv32_top)
    input  logic [31:0] xbus_adr,
    input  logic [31:0] xbus_dat_w,
    input  logic        xbus_we,
    input  logic [3:0]  xbus_sel,
    input  logic        xbus_stb,
    input  logic        xbus_cyc,
    output logic [31:0] xbus_dat_r,
    output logic        xbus_ack,
    output logic        xbus_err,

    // APB4 requester
    output logic [AW-1:0] paddr,
    output logic          psel,
    output logic          penable,
    output logic          pwrite,
    output logic [31:0]   pwdata,
    output logic [3:0]    pstrb,
    output logic [2:0]    pprot,
    input  logic [31:0]   prdata,
    input  logic          pready,
    input  logic          pslverr
);

    typedef enum logic [1:0] {IDLE, SETUP, ACCESS, RESP} state_t;
    state_t state;

    assign pprot   = 3'b000;
    assign psel    = (state == SETUP) || (state == ACCESS);
    assign penable = (state == ACCESS);

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) begin
            state      <= IDLE;
            paddr      <= '0;
            pwrite     <= 1'b0;
            pwdata     <= '0;
            pstrb      <= '0;
            xbus_dat_r <= '0;
            xbus_ack   <= 1'b0;
            xbus_err   <= 1'b0;
        end else begin
            xbus_ack <= 1'b0;
            xbus_err <= 1'b0;
            case (state)
                IDLE: begin
                    if (xbus_cyc && xbus_stb) begin
                        paddr  <= xbus_adr[AW-1:0];
                        pwrite <= xbus_we;
                        pwdata <= xbus_dat_w;
                        pstrb  <= xbus_we ? xbus_sel : 4'b0000;   // APB4: pstrb must be 0 on reads
                        state  <= SETUP;
                    end
                end
                SETUP: begin
                    state <= xbus_cyc ? ACCESS : IDLE;           // CPU timed out: abandon
                end
                ACCESS: begin
                    if (!xbus_cyc) begin
                        state <= IDLE;                            // abandoned mid-access
                    end else if (pready) begin
                        xbus_dat_r <= pwrite ? 32'h0 : prdata;
                        xbus_ack   <= !pslverr;
                        xbus_err   <= pslverr;
                        state      <= RESP;
                    end
                end
                RESP: begin
                    state <= IDLE;                                // ack/err visible this cycle
                end
                default: state <= IDLE;
            endcase
        end
    end

endmodule
