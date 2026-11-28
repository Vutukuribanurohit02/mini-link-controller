// -----------------------------------------------------------------------------
// tb_uart_apb_v2.sv — self-checking testbench for UART/APB v2 (docs/uart_v2_spec.md)
// Icarus: iverilog -g2012. Prints "TB PASS" or "TB FAIL (<n> errors)".
//
// The TB is black-box: it only uses the APB port, tx/rx pins and irq, so any
// implementation that meets the spec passes. Each check prints its test name on failure.
// -----------------------------------------------------------------------------
`timescale 1ns/1ps
module tb_uart_apb_v2;
    localparam int AW = 5, DEPTH = 16, DEF_DIV = 54;
    localparam real TCLK = 10.0;                                 // 100 MHz
    localparam logic [AW-1:0] A_TX = 5'h00, A_RX = 5'h04, A_ST = 5'h08,
                              A_BAUD = 5'h0C, A_CTRL = 5'h10, A_ID = 5'h14, A_UNMAPPED = 5'h18;
    // STATUS bits
    localparam int TX_BUSY = 0, RX_AVAIL = 1, TX_FULL = 2, TX_IDLE = 3,
                   RX_OVR = 4, TX_OVF = 5, FRAME_ERR = 6;
    // CTRL bits
    localparam logic [31:0] RX_IE = 32'h1, TX_IE = 32'h2, ERR_IE = 32'h4, LOOPBACK = 32'h8;

    logic PCLK = 1'b0, PRESETn = 1'b0;
    always #(TCLK/2) PCLK = ~PCLK;

    logic [AW-1:0] PADDR = '0;
    logic          PWRITE = 1'b0, PSEL = 1'b0, PENABLE = 1'b0;
    logic [31:0]   PWDATA = '0, PRDATA;
    logic          PREADY, tx, irq;
    logic          rx_line = 1'b1;

    uart_apb #(.ADDR_WIDTH(AW), .FIFO_DEPTH(DEPTH), .DEFAULT_DIV(DEF_DIV)) dut (
        .PCLK, .PRESETn, .PADDR, .PWRITE, .PSEL, .PENABLE, .PWDATA, .PRDATA, .PREADY,
        .tx, .rx(rx_line), .irq);

    // ------------------------------------------------------------------ bookkeeping
    int    errors = 0;
    string test   = "init";
    task automatic fail(input string msg);
        errors++;
        $display("ERROR [%s] t=%0t: %s", test, $time, msg);
    endtask
    task automatic expect32(input string what, input logic [31:0] got, input logic [31:0] want);
        if (got !== want) fail($sformatf("%s: got 0x%08h want 0x%08h", what, got, want));
    endtask
    task automatic expect_bit(input string what, input logic got, input logic want);
        if (got !== want) fail($sformatf("%s: got %b want %b", what, got, want));
    endtask

    // ------------------------------------------------------------------ APB3 requester
    task automatic apb(input logic w, input logic [AW-1:0] a, input logic [31:0] d,
                       output logic [31:0] r);
        @(posedge PCLK); #1;
        PSEL = 1'b1; PENABLE = 1'b0; PWRITE = w; PADDR = a; PWDATA = d;   // SETUP
        @(posedge PCLK); #1;
        PENABLE = 1'b1;                                                  // ACCESS
        @(negedge PCLK);
        while (PREADY !== 1'b1) @(negedge PCLK);
        r = PRDATA;                                                      // sample mid-cycle
        @(posedge PCLK); #1;                                             // transfer completes
        PSEL = 1'b0; PENABLE = 1'b0; PWRITE = 1'b0;
    endtask
    task automatic wr(input logic [AW-1:0] a, input logic [31:0] d);
        logic [31:0] dummy; apb(1'b1, a, d, dummy);
    endtask
    task automatic rd(input logic [AW-1:0] a, output logic [31:0] r);
        apb(1'b0, a, 32'h0, r);
    endtask

    // ------------------------------------------------------------------ serial driver (TB -> DUT rx)
    task automatic uart_send(input logic [7:0] b, input real bit_ns, input logic good_stop = 1'b1);
        rx_line = 1'b0;            #(bit_ns);
        for (int i = 0; i < 8; i++) begin rx_line = b[i]; #(bit_ns); end
        rx_line = good_stop;       #(bit_ns);
        rx_line = 1'b1;            #(bit_ns);   // one idle bit between bytes
    endtask

    // ------------------------------------------------------------------ serial monitor (DUT tx -> TB)
    real        mon_bit_ns = 16.0 * DEF_DIV * TCLK;
    logic [7:0] txq [0:255];
    int         txq_n = 0;
    initial begin
        wait (PRESETn === 1'b1);
        forever begin
            logic [7:0] b;
            @(negedge tx);
            #(mon_bit_ns * 0.5);
            if (tx !== 1'b0) fail("tx monitor: start bit not low at mid-bit");
            for (int i = 0; i < 8; i++) begin #(mon_bit_ns); b[i] = tx; end
            #(mon_bit_ns);
            if (tx !== 1'b1) fail("tx monitor: stop bit not high");
            txq[txq_n] = b; txq_n++;
        end
    end

    // ------------------------------------------------------------------ helpers
    logic [31:0] r, st;
    task automatic set_div(input int div);
        wr(A_BAUD, div);
        mon_bit_ns = 16.0 * div * TCLK;
    endtask
    task automatic wait_tx_idle(input int timeout_bits = 4000);
        int n = 0;
        do begin
            rd(A_ST, st);
            n++;
            if (n > timeout_bits) begin fail("timeout waiting for TX_IDLE"); st[TX_IDLE] = 1'b1; end
            else #(mon_bit_ns);
        end while (st[TX_IDLE] !== 1'b1);
        #(mon_bit_ns * 2);        // let the monitor finish the last stop bit
    endtask
    task automatic pop_expect(input logic [7:0] want);
        rd(A_RX, r);
        expect32("RXDATA pop", r, {24'h0, want});
    endtask
    task automatic drain_rx;
        do rd(A_RX, r); while (r[31] !== 1'b1);
    endtask

    // ------------------------------------------------------------------ tests
    initial begin
        repeat (5) @(posedge PCLK);
        PRESETn = 1'b1;
        repeat (5) @(posedge PCLK);

        // T1: reset values
        test = "T1 reset";
        rd(A_ID, r);   expect32("ID", r, 32'h5541_0002);
        rd(A_BAUD, r); expect32("BAUDDIV reset", r, DEF_DIV);
        rd(A_CTRL, r); expect32("CTRL reset", r, 32'h0);
        rd(A_ST, r);   expect32("STATUS reset", r, 32'h0000_0008);
        rd(A_TX, r);   expect32("TXDATA reads 0", r, 32'h0);
        rd(A_UNMAPPED, r); expect32("unmapped read", r, 32'h0);
        expect_bit("irq after reset", irq, 1'b0);
        expect_bit("tx idle high", tx, 1'b1);

        // T2: register masks
        test = "T2 masks";
        wr(A_CTRL, 32'hFFFF_FFFF);  rd(A_CTRL, r); expect32("CTRL mask", r, 32'h0000_1F0F);
        wr(A_CTRL, 32'h0);
        wr(A_BAUD, 32'hFFFF_FFFF);  rd(A_BAUD, r); expect32("BAUDDIV mask", r, 32'h0000_FFFF);
        wr(A_ID, 32'h0);            rd(A_ID, r);   expect32("ID read-only", r, 32'h5541_0002);
        rd(A_ST, r);                expect32("STATUS unaffected", r, 32'h0000_0008);

        // T3: transmit order (fast baud for sim speed)
        test = "T3 tx order";
        set_div(4);
        txq_n = 0;
        wr(A_TX, 8'hA5); wr(A_TX, 8'h00); wr(A_TX, 8'hFF); wr(A_TX, 8'h7E); wr(A_TX, 8'h3C);
        rd(A_ST, st); expect_bit("TX_IDLE low while sending", st[TX_IDLE], 1'b0);
        expect_bit("TX_BUSY high while sending", st[TX_BUSY], 1'b1);
        wait_tx_idle();
        if (txq_n != 5) fail($sformatf("expected 5 bytes on tx, saw %0d", txq_n));
        else begin
            expect32("byte0", txq[0], 8'hA5); expect32("byte1", txq[1], 8'h00);
            expect32("byte2", txq[2], 8'hFF); expect32("byte3", txq[3], 8'h7E);
            expect32("byte4", txq[4], 8'h3C);
        end

        // T4: TX FIFO full and overflow
        test = "T4 tx overflow";
        set_div(50);                       // slow, so the FIFO cannot drain during the burst
        txq_n = 0;
        begin
            int acc = 0;
            do begin
                wr(A_TX, 8'h10 + acc[7:0]);
                acc++;
                rd(A_ST, st);
            end while (st[TX_FULL] !== 1'b1 && acc < 4 * DEPTH);
            if (st[TX_FULL] !== 1'b1) fail("TX_FULL never set");
            expect32("TX_COUNT when full", st[23:16], DEPTH);
            if (acc != DEPTH && acc != DEPTH + 1)
                fail($sformatf("accepted %0d bytes before full, expected %0d or %0d", acc, DEPTH, DEPTH + 1));
            expect_bit("no overflow yet", st[TX_OVF], 1'b0);
            wr(A_TX, 8'hEE);               // must be discarded
            rd(A_ST, st);  expect_bit("TX_OVERFLOW set", st[TX_OVF], 1'b1);
            wr(A_ST, 32'h0); rd(A_ST, st); expect_bit("W1C: writing 0 keeps flag", st[TX_OVF], 1'b1);
            wr(A_ST, 32'h1 << TX_OVF); rd(A_ST, st); expect_bit("W1C clears TX_OVERFLOW", st[TX_OVF], 1'b0);
            wait_tx_idle(20000);
            if (txq_n != acc) fail($sformatf("sent %0d bytes, expected %0d", txq_n, acc));
            for (int i = 0; i < txq_n && i < acc; i++)
                expect32($sformatf("burst byte %0d", i), txq[i], 8'h10 + i);
        end

        // T5: receive order, RX_COUNT, empty read
        test = "T5 rx basic";
        set_div(4);
        uart_send(8'h5A, mon_bit_ns); uart_send(8'h7D, mon_bit_ns); uart_send(8'h01, mon_bit_ns);
        rd(A_ST, st);
        expect_bit("RX_AVAIL", st[RX_AVAIL], 1'b1);
        expect32("RX_COUNT", st[15:8], 3);
        pop_expect(8'h5A); pop_expect(8'h7D); pop_expect(8'h01);
        rd(A_RX, r); expect32("pop when empty", r, 32'h8000_0000);
        rd(A_ST, st); expect_bit("RX_AVAIL cleared", st[RX_AVAIL], 1'b0);

        // T6: RX overrun keeps FIFO contents
        test = "T6 rx overrun";
        for (int i = 0; i < DEPTH + 2; i++) uart_send(8'h40 + i, mon_bit_ns);
        rd(A_ST, st);
        expect32("RX_COUNT full", st[15:8], DEPTH);
        expect_bit("RX_OVERRUN set", st[RX_OVR], 1'b1);
        for (int i = 0; i < DEPTH; i++) pop_expect(8'h40 + i);
        rd(A_RX, r); expect32("empty after overrun drain", r, 32'h8000_0000);
        wr(A_ST, 32'h1 << RX_OVR); rd(A_ST, st); expect_bit("W1C clears RX_OVERRUN", st[RX_OVR], 1'b0);

        // T7: framing error discards byte, receiver resynchronises
        test = "T7 frame error";
        uart_send(8'h3C, mon_bit_ns, 1'b0);
        #(mon_bit_ns * 3);
        rd(A_ST, st);
        expect_bit("FRAME_ERR set", st[FRAME_ERR], 1'b1);
        expect32("bad byte discarded", st[15:8], 0);
        uart_send(8'hC3, mon_bit_ns);
        pop_expect(8'hC3);
        wr(A_ST, 32'h1 << FRAME_ERR); rd(A_ST, st); expect_bit("W1C clears FRAME_ERR", st[FRAME_ERR], 1'b0);

        // T8: interrupts
        test = "T8 irq rx threshold";
        wr(A_CTRL, RX_IE | (32'd4 << 8));
        for (int i = 0; i < 3; i++) uart_send(8'h90 + i, mon_bit_ns);
        expect_bit("irq below threshold", irq, 1'b0);
        uart_send(8'h93, mon_bit_ns);
        expect_bit("irq at threshold", irq, 1'b1);
        pop_expect(8'h90);
        expect_bit("irq after pop below threshold", irq, 1'b0);
        drain_rx();
        wr(A_CTRL, RX_IE);                 // RX_THRESH = 0 behaves as 1
        uart_send(8'h11, mon_bit_ns);
        expect_bit("irq with threshold 0 -> 1", irq, 1'b1);
        drain_rx();
        expect_bit("irq clears when empty", irq, 1'b0);

        test = "T8 irq tx idle";
        wr(A_CTRL, TX_IE);
        expect_bit("irq when TX idle", irq, 1'b1);
        txq_n = 0;
        wr(A_TX, 8'h55);
        repeat (2) @(posedge PCLK);
        expect_bit("irq drops while sending", irq, 1'b0);
        wait_tx_idle();
        expect_bit("irq back when idle", irq, 1'b1);

        test = "T8 irq error";
        wr(A_CTRL, ERR_IE);
        expect_bit("no error irq", irq, 1'b0);
        uart_send(8'h00, mon_bit_ns, 1'b0);
        #(mon_bit_ns * 3);
        expect_bit("error irq on frame error", irq, 1'b1);
        wr(A_ST, 32'h1 << FRAME_ERR);
        repeat (2) @(posedge PCLK);
        expect_bit("error irq cleared by W1C", irq, 1'b0);
        wr(A_CTRL, 32'h0);
        expect_bit("irq off with IE=0", irq, 1'b0);

        // T9: internal loopback
        test = "T9 loopback";
        wr(A_CTRL, LOOPBACK);
        txq_n = 0;
        wr(A_TX, 8'hDE); wr(A_TX, 8'hAD); wr(A_TX, 8'hBE); wr(A_TX, 8'hEF);
        fork
            begin : drive_noise    // external rx must be ignored in loopback
                uart_send(8'h00, mon_bit_ns);
            end
        join_none
        wait_tx_idle();
        #(mon_bit_ns * 12);
        if (txq_n != 0) fail("tx pin toggled during loopback");
        pop_expect(8'hDE); pop_expect(8'hAD); pop_expect(8'hBE); pop_expect(8'hEF);
        rd(A_RX, r); expect32("only looped-back bytes received", r, 32'h8000_0000);
        wr(A_CTRL, 32'h0);

        // T10: real baud rates (TB uses the exact nominal bit time, DUT its divided rate)
        test = "T10 115200";
        set_div(54);
        txq_n = 0;
        uart_send(8'h4B, 1.0e9 / 115200.0); uart_send(8'hB4, 1.0e9 / 115200.0);
        pop_expect(8'h4B); pop_expect(8'hB4);
        wr(A_TX, 8'h69); wait_tx_idle();
        if (txq_n != 1 || txq[0] !== 8'h69) fail("tx at 115200");

        test = "T10 625000";
        set_div(10);
        txq_n = 0;
        for (int i = 0; i < 8; i++) uart_send(8'hA0 + i, 1.0e9 / 625000.0);
        for (int i = 0; i < 8; i++) pop_expect(8'hA0 + i);
        wr(A_TX, 8'h96); wait_tx_idle();
        if (txq_n != 1 || txq[0] !== 8'h96) fail("tx at 625000");

        if (errors == 0) $display("TB PASS");
        else             $display("TB FAIL (%0d errors)", errors);
        $finish;
    end

    initial begin
        #50_000_000;
        $display("TB FAIL (global timeout)");
        $finish;
    end
endmodule
