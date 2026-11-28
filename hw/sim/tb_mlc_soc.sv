// -----------------------------------------------------------------------------
// tb_mlc_soc.sv — full-system simulation: NEORV32 (GHDL->Verilog) + bridge + UART v2,
// running the real firmware from IMEM (fw/app/boot, built with SIM=1).
//
// Checks: boot banner + self-test on the console, then link echo: the TB sends a
// message into JA2 at 625 kbaud and expects the same bytes back on JA1.
// Prints "SOC PASS" / "SOC FAIL".
// -----------------------------------------------------------------------------
`timescale 1ns/1ps
module tb_mlc_soc;
    localparam real CON_BIT  = 1000.0;     // console 1 Mbaud (MLC_SIM build)
    localparam real LINK_BIT = 1600.0;     // link 625 kbaud

    logic clk = 1'b0, rstn = 1'b0;
    always #5 clk = ~clk;

    logic con_tx;                // FPGA -> PC (UART_RXD_OUT)
    logic link_tx;               // JA1
    logic link_rx = 1'b1;        // JA2
    logic [7:0] led;

    mlc_top #(.BOOT_MODE(2)) dut (
        .CLK100MHZ(clk), .CPU_RESETN(rstn),
        .UART_TXD_IN(1'b1), .UART_RXD_OUT(con_tx),
        .LED(led), .JA1(link_tx), .JA2(link_rx));

    // ---------------- console decoder ----------------
    string line = "";
    bit    sched_started = 0, selftest_ok = 0, probe_ok = 0;
    int    stats_lines = 0;
    initial begin
        logic [7:0] c;
        wait (rstn);
        forever begin
            @(negedge con_tx);
            #(CON_BIT * 1.5);
            for (int i = 0; i < 8; i++) begin c[i] = con_tx; #(CON_BIT); end
            if (c == 8'h0A) begin
                $display("[console] %s", line);
                if (line.substr(0, 16) == "uart_v2 probe    " && line.len() > 21 && line.substr(20, 21) == "ok") probe_ok = 1;
                if (line.substr(0, 16) == "uart_v2 loopback " && line.len() > 21 && line.substr(20, 21) == "ok") selftest_ok = 1;
                if (line == "scheduler start") sched_started = 1;
                if (line.len() > 7 && line.substr(0, 6) == "[stats]") stats_lines++;
                line = "";
            end else if (c != 8'h0D) begin
                line = {line, string'(c)};
            end
        end
    end

    // ---------------- link: send and capture echo ----------------
    localparam int MSG_LEN = 12;
    // includes the HDLC flag/escape bytes and 0x00/0xFF on purpose
    localparam logic [8*MSG_LEN-1:0] MSG = {8'h7E, "HELLO", 8'h7D, 8'h00, 8'hFF, "-ML"};
    function automatic logic [7:0] msg(input int i);
        return MSG[8*(MSG_LEN-1-i) +: 8];
    endfunction
    logic [7:0] echo [64];
    int echo_n = 0;

    task automatic link_send(input logic [7:0] b);
        link_rx = 1'b0; #(LINK_BIT);
        for (int i = 0; i < 8; i++) begin link_rx = b[i]; #(LINK_BIT); end
        link_rx = 1'b1; #(LINK_BIT);
    endtask

    initial begin
        logic [7:0] b;
        wait (rstn);
        #2000;
        forever begin
            @(negedge link_tx);
            #(LINK_BIT * 1.5);
            for (int i = 0; i < 8; i++) begin b[i] = link_tx; #(LINK_BIT); end
            if (echo_n < 64) echo[echo_n] = b;
            echo_n++;
        end
    end

    // ---------------- sequence ----------------
    int errors = 0;
    initial begin
        #200 rstn = 1'b1;
        wait (sched_started);
        #20000;
        for (int i = 0; i < MSG_LEN; i++) link_send(msg(i));
        #(LINK_BIT * 10 * (MSG_LEN + 4));
        wait (stats_lines >= 2);
        if (!probe_ok)    begin $display("ERROR: probe not ok");     errors++; end
        if (!selftest_ok) begin $display("ERROR: self-test not ok"); errors++; end
        if (echo_n != MSG_LEN) begin $display("ERROR: echoed %0d bytes, expected %0d", echo_n, MSG_LEN); errors++; end
        for (int i = 0; i < MSG_LEN && i < echo_n; i++)
            if (echo[i] !== msg(i)) begin $display("ERROR: echo[%0d]=%h want %h", i, echo[i], msg(i)); errors++; end
        if (led[1] !== 1'b1) begin $display("ERROR: LED1 (boot ok) not set"); errors++; end
        $display("echo: %0d/%0d bytes, LED=%b, simulated %.2f ms", echo_n, MSG_LEN, led, $realtime / 1.0e6);
        if (errors == 0) $display("SOC PASS");
        else             $display("SOC FAIL (%0d errors)", errors);
        $finish;
    end
    initial begin #30_000_000; $display("SOC FAIL (timeout)"); $finish; end
endmodule
