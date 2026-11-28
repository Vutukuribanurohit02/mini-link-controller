// Self-checking testbench for xbus2apb_bridge (Icarus: iverilog -g2012).
// Models the NEORV32 XBUS requester (one-cycle stb, cyc held until ack/err) and an APB4
// register-file completer with programmable wait states and an error address.
`timescale 1ns/1ps
module tb_xbus2apb;
    logic clk = 0, rstn = 0;
    always #5 clk = ~clk;

    logic [31:0] adr, dw, dr;  logic we, stb, cyc, ack, err;  logic [3:0] sel;
    logic [11:0] paddr; logic psel, penable, pwrite, pready, pslverr;
    logic [31:0] pwdata, prdata; logic [3:0] pstrb; logic [2:0] pprot;

    xbus2apb_bridge #(.AW(12)) dut (
        .clk, .rstn,
        .xbus_adr(adr), .xbus_dat_w(dw), .xbus_we(we), .xbus_sel(sel), .xbus_stb(stb), .xbus_cyc(cyc),
        .xbus_dat_r(dr), .xbus_ack(ack), .xbus_err(err),
        .paddr, .psel, .penable, .pwrite, .pwdata, .pstrb, .pprot, .prdata, .pready, .pslverr);

    // ---------------- APB completer model ----------------
    logic [31:0] regs [0:15];
    int unsigned wait_states = 0, wcnt = 0;
    localparam logic [11:0] ERR_ADDR = 12'hFFC;

    always_comb begin
        pready  = psel && penable && (wcnt >= wait_states);
        pslverr = pready && (paddr == ERR_ADDR);
        prdata  = regs[paddr[5:2]];
    end
    always_ff @(posedge clk) begin
        if (psel && penable && !pready) wcnt <= wcnt + 1; else wcnt <= 0;
        if (psel && penable && pready && pwrite && !pslverr)
            for (int b = 0; b < 4; b++) if (pstrb[b]) regs[paddr[5:2]][8*b +: 8] <= pwdata[8*b +: 8];
    end

    // ---------------- APB protocol checks ----------------
    int errors = 0;
    logic [11:0] paddr_q; logic pwrite_q; logic in_access_q; logic psel_q = 0, penable_q = 0;
    always_ff @(posedge clk) begin
        if (rstn) begin
            if (penable && !psel) begin $display("ERROR: penable without psel"); errors++; end
            if (in_access_q && psel && (paddr != paddr_q || pwrite != pwrite_q)) begin
                $display("ERROR: paddr/pwrite changed during transfer"); errors++; end
            if (psel && !pwrite && pstrb != 0) begin $display("ERROR: pstrb != 0 on read"); errors++; end
            if (penable && !penable_q && !(psel_q && !penable_q)) begin
                $display("ERROR: ACCESS phase without a preceding SETUP phase"); errors++; end
        end
        paddr_q <= paddr; pwrite_q <= pwrite; psel_q <= psel; penable_q <= penable; in_access_q <= psel && !(penable && pready);
    end

    // ---------------- XBUS requester (NEORV32 behaviour) ----------------
    task automatic xbus(input logic w, input logic [31:0] a, input logic [31:0] d, input logic [3:0] s,
                        output logic [31:0] rd, output logic e);
        @(posedge clk); adr <= a; dw <= d; we <= w; sel <= s; stb <= 1; cyc <= 1;
        @(posedge clk); stb <= 0;                              // stb is a single-cycle pulse
        while (!(ack || err)) @(posedge clk);
        rd = dr; e = err; cyc <= 0;
    endtask

    logic [31:0] r; logic e;
    task automatic check(input string what, input logic [31:0] got, want);
        if (got !== want) begin $display("ERROR %s: got %h want %h", what, got, want); errors++; end
    endtask

    initial begin
        for (int i = 0; i < 16; i++) regs[i] = 0;
        {stb, cyc, we, adr, dw, sel} = 0;
        repeat (3) @(posedge clk); rstn = 1;

        for (int ws = 0; ws <= 3; ws++) begin
            wait_states = ws;
            xbus(1, 32'hF000_0004, 32'hA5A5_0000 + ws, 4'hF, r, e); check("write err", e, 0);
            xbus(0, 32'hF000_0004, 0, 4'hF, r, e);               check("readback", r, 32'hA5A5_0000 + ws);
        end
        wait_states = 0;
        xbus(1, 32'hF000_0008, 32'h1122_3344, 4'hF, r, e);
        xbus(1, 32'hF000_0008, 32'hDDCC_BBAA, 4'b0101, r, e);   // byte lanes 0 and 2 only
        xbus(0, 32'hF000_0008, 0, 4'hF, r, e);                    check("byte strobes", r, 32'h11CC_33AA);
        xbus(0, 32'hF000_0FFC, 0, 4'hF, r, e);                    check("slverr->err", e, 1);
        xbus(0, 32'hF000_0004, 0, 4'hF, r, e);                    check("recovers after err", e, 0);

        if (errors == 0) $display("TB PASS"); else $display("TB FAIL (%0d errors)", errors);
        $finish;
    end
    initial begin #100000 $display("TB FAIL (timeout)"); $finish; end
endmodule
