// -----------------------------------------------------------------------------
// tb_mlc_soc.sv — full-system simulation: NEORV32 (GHDL->Verilog) + bridge + UART v2,
// running the real firmware from IMEM (fw/app/boot, built with SIM=1).
//
// Checks: boot banner + self-test on the console, then link echo: the TB sends a
// message into JA2 at 625 kbaud and expects the same bytes back on JA1. Then it jumpers
// JA1 to JA2 (like the wire on the board), presses 'w' on the console and expects
// "wire test: PASS". Prints "SOC PASS" / "SOC FAIL".
// -----------------------------------------------------------------------------
`timescale 1ns/1ps
module tb_mlc_soc;
    localparam real CON_BIT  = 1000.0;     // console 1 Mbaud (MLC_SIM build)
    localparam real LINK_BIT = 1600.0;     // link 625 kbaud

    logic clk = 1'b0, rstn = 1'b0;
    always #5 clk = ~clk;

    logic con_tx;                // FPGA -> PC (UART_RXD_OUT)
    logic link_tx;               // JA1
    logic link_rx = 1'b1;        // JA2 (driven by the TB)
    logic con_rx  = 1'b1;        // PC -> FPGA (UART_TXD_IN)
    logic loop_en = 1'b0;        // 1 = JA1 jumpered to JA2
    wire  ja2 = loop_en ? link_tx : link_rx;
    logic [7:0] led;

    mlc_top #(.BOOT_MODE(2)) dut (
        .CLK100MHZ(clk), .CPU_RESETN(rstn),
        .UART_TXD_IN(con_rx), .UART_RXD_OUT(con_tx),
        .LED(led), .JA1(link_tx), .JA2(ja2));

    // ---------------- console decoder ----------------
    string line = "";
    bit    sched_started = 0, selftest_ok = 0, probe_ok = 0, wire_pass = 0, wire_fail = 0, link_on = 0;
    bit    dsp_pass = 0, dsp_done = 0, upd_handover = 0, upd_boot = 0;
    int    link_on_count = 0;
    // another task's console line can be cut short and run into the next one: search anywhere
    function automatic bit has(string s, string sub);
        for (int i = 0; i + sub.len() <= s.len(); i++)
            if (s.substr(i, i + sub.len() - 1) == sub) return 1;
        return 0;
    endfunction
    int    stats_lines = 0, keys_lines = 0, baud_ok = 0;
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
                if (line.len() > 14 && line.substr(0, 14) == "wire test: PASS") wire_pass = 1;
                if (line.len() > 5 && line.substr(0, 4) == "keys:") keys_lines++;
                if (line.len() > 13 && line.substr(0, 12) == "link baud: ok") baud_ok++;
                if (line.len() > 13 && line.substr(0, 12) == "link mode: ok") begin link_on = 1; link_on_count++; end
                if (has(line, "handing over to the loader")) upd_handover = 1;
                if (has(line, "started by the update loader")) upd_boot = 1;
                if (line == "dsp bench: PASS") begin dsp_pass = 1; dsp_done = 1; end
                if (line == "dsp bench: FAIL") dsp_done = 1;
                if (line.len() > 14 && line.substr(0, 14) == "wire test: FAIL") wire_fail = 1;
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
    // link mode: everything the FPGA sends on JA1 goes to a file for link_vectors.py
    int   link_fd = 0;
    bit   link_cap = 0;
    logic [7:0] lvec [0:1023];
    int   lvec_n = 0;

    task automatic con_send(input logic [7:0] b);
        con_rx = 1'b0; #(CON_BIT);
        for (int i = 0; i < 8; i++) begin con_rx = b[i]; #(CON_BIT); end
        con_rx = 1'b1; #(CON_BIT);
    endtask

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
            if (link_cap) $fwrite(link_fd, "%02x\n", b);
            else begin
                if (echo_n < 64) echo[echo_n] = b;
                echo_n++;
            end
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

        // jumper JA1 -> JA2 and run the console wire test
        loop_en = 1'b1;
        con_send("w");
        wait (wire_pass || wire_fail);
        if (!wire_pass) begin $display("ERROR: wire test did not pass"); errors++; end
        // runtime baud switch: 625000 -> 115200 -> 625000 (no traffic, just the register path)
        con_send("b");
        wait (baud_ok >= 1);
        con_send("b");
        wait (baud_ok >= 2);
        // only 'w' and 'b' were sent: any help line means the console saw keys that were never pressed
        // DSP benchmark on the simulated SoC (same firmware as the board): must report PASS
        con_send("d");
        wait (dsp_done);
        if (!dsp_pass) begin $display("ERROR: dsp bench did not pass"); errors++; end

        // link mode: laptop-side frames from link_vectors.py in, FPGA's ACKs + echoes captured
        loop_en = 1'b0;
        link_fd = $fopen("build/soc_link_out.hex", "w");
        for (int i = 0; i < 1024; i++) lvec[i] = 8'hxx;
        $readmemh("build/soc_link_in.hex", lvec);
        while (lvec_n < 1024 && !$isunknown(lvec[lvec_n])) lvec_n++;
        con_send("l");
        wait (link_on);
        link_cap = 1'b1;
        #20000;
        for (int i = 0; i < lvec_n; i++) link_send(lvec[i]);
        #(LINK_BIT * 10 * (lvec_n + 250));
        link_cap = 1'b0;
        $fclose(link_fd);
        $display("link: sent %0d wire bytes in link mode", lvec_n);

        // firmware update over the link: UPDATE request, ACK its reply, then the loader protocol
        begin
            logic [7:0] uv [0:511];
            int un;
            int ldr_fd;
            for (int i = 0; i < 512; i++) uv[i] = 8'hxx;
            $readmemh("build/soc_upd_req.hex", uv);
            un = 0; while (un < 512 && !$isunknown(uv[un])) un++;
            for (int i = 0; i < un; i++) link_send(uv[i]);
            #(LINK_BIT * 10 * 120);                      // the device answers
            for (int i = 0; i < 512; i++) uv[i] = 8'hxx;
            $readmemh("build/soc_upd_ack.hex", uv);
            un = 0; while (un < 512 && !$isunknown(uv[un])) un++;
            for (int tries = 0; tries < 20 && !upd_handover; tries++) begin
                for (int i = 0; i < un; i++) link_send(uv[i]);
                #(LINK_BIT * 10 * 200);
            end
            if (!upd_handover) begin $display("ERROR: no handover to the update loader"); errors++; end
            #(LINK_BIT * 10 * 50);
            ldr_fd = $fopen("build/soc_ldr_out.hex", "w");
            link_fd = ldr_fd;
            link_cap = 1'b1;
            for (int i = 0; i < 512; i++) uv[i] = 8'hxx;
            $readmemh("build/soc_ldr_in.hex", uv);
            un = 0; while (un < 512 && !$isunknown(uv[un])) un++;
            for (int i = 0; i < un; i++) begin
                link_send(uv[i]);
                if (i > 0 && uv[i] == 8'h7E && uv[i-1] != 8'h7E) #(LINK_BIT * 10 * 150);   // after each frame: the 1 KB CRC-32 takes ~1.2 ms
            end
            wait (upd_boot || $realtime > 190.0e6);
            #(LINK_BIT * 10 * 20);
            link_cap = 1'b0;
            $fclose(ldr_fd);
            if (!upd_boot) begin $display("ERROR: the image did not restart from the loader"); errors++; end
            wait (link_on_count >= 2 || $realtime > 195.0e6);
            if (link_on_count < 2) begin $display("ERROR: link mode not back on after the update boot"); errors++; end
            $display("update: handover %0d, loader-started boot %0d, link mode back %0d", upd_handover, upd_boot, link_on_count >= 2);
        end

        if (baud_ok != 2) begin $display("ERROR: baud switch lines %0d, expected 2", baud_ok); errors++; end
        if (keys_lines != 0) begin $display("ERROR: %0d spurious console key events", keys_lines); errors++; end
        if (wire_pass) $display("echo: %0d/%0d bytes, wire test PASS, LED=%b, simulated %.2f ms", MSG_LEN, MSG_LEN, led, $realtime / 1.0e6);
        else           $display("echo: wire test FAIL, LED=%b, simulated %.2f ms", led, $realtime / 1.0e6);
        if (errors == 0) $display("SOC PASS");
        else             $display("SOC FAIL (%0d errors)", errors);
        $finish;
    end
    initial begin #200_000_000; $display("SOC FAIL (timeout)"); $finish; end
endmodule
