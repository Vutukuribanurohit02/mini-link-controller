`ifndef CFU_VECTORS
`define CFU_VECTORS "build/cfu/cfu_vectors.txt"
`endif
// Same vectors as tb_cfu_dsp.vhd, against the GHDL-synthesised Verilog netlist of the CFU (the
// form the full-system simulation uses). Prints "CFU NETLIST PASS" / "CFU NETLIST FAIL".
module tb_cfu_netlist;
  reg clk=0, rstn=0, start=0; reg [31:0] inst=0, rs1=0, rs2=0, rs3=0; wire [31:0] res; wire valid;
  neorv32_cpu_alu_cfu dut(.clk_i(clk),.rstn_i(rstn),.start_i(start),.inst_i(inst),.rs1_i(rs1),.rs2_i(rs2),.rs3_i(rs3),.result_o(res),.valid_o(valid));
  always #5 clk=~clk;
  integer fd, op, n=0, bad=0, r; reg [31:0] a,b,c,e;
  initial begin
    fd=$fopen(`CFU_VECTORS,"r");
    #20 @(posedge clk) rstn=1;
    while (!$feof(fd)) begin
      r=$fscanf(fd,"%d %h %h %h %h\n",op,a,b,c,e);
      inst = (op==0)?32'h0B:(op==1)?32'h100B:(op==2)?32'h200B:32'h2B; rs1=a; rs2=b; rs3=c;
      start=1; @(posedge clk); #1 start=0;
      while(!valid) @(posedge clk);
      #1; if (res!==e) begin bad=bad+1; if (bad<4) $display("MISMATCH op %0d a %h b %h got %h exp %h",op,a,b,res,e); end
      n=n+1; inst=32'h33; @(posedge clk); #1;
    end
    $display("cfu netlist: %0d vectors, %0d mismatches", n, bad); if (bad == 0 && n > 0) $display("CFU NETLIST PASS"); else $display("CFU NETLIST FAIL"); $finish;
  end
endmodule
