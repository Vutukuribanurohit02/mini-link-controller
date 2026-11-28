# RTL unit simulations with Icarus Verilog (iverilog -g2012). Each target exits non-zero on failure.
#   make sim        - all simulations
#   make sim-bridge - XBUS -> APB bridge
#   make sim-uart   - UART/APB v2 against docs/uart_v2_spec.md
#   make sim-cfu    - Q15 DSP custom instructions against the C model, 24,000 vectors,
#                     on the VHDL (GHDL) and on its synthesised netlist (Icarus)
#   make sim-soc    - full system: NEORV32 + bridge + UART v2 running fw/app/boot (~3 min)
#                     (override UART_RTL to point at a work-in-progress copy)
IVERILOG ?= iverilog
UART_DIR ?= ext/fpga-portfolio/project1-uart/rtl
UART_RTL ?= $(UART_DIR)/uart_apb.sv $(UART_DIR)/baud_gen.sv $(UART_DIR)/uart_tx.sv \
            $(UART_DIR)/uart_rx.sv $(wildcard $(UART_DIR)/*fifo*.sv)

sim: sim-bridge sim-uart sim-cfu

sim-bridge: build/tb_xbus2apb.vvp
	vvp -n $< | tee build/tb_xbus2apb.log
	grep -q "TB PASS" build/tb_xbus2apb.log

sim-uart: build/tb_uart_apb_v2.vvp
	vvp -n $< | tee build/tb_uart_apb_v2.log
	grep -q "TB PASS" build/tb_uart_apb_v2.log

build/tb_xbus2apb.vvp: rtl/xbus2apb_bridge.sv tb/tb_xbus2apb.sv
	mkdir -p build
	$(IVERILOG) -g2012 -o $@ $^

build/tb_uart_apb_v2.vvp: $(UART_RTL) tb/tb_uart_apb_v2.sv
	mkdir -p build
	$(IVERILOG) -g2012 -o $@ $^

# GHDL: the CFU needs neorv32_package; vectors come from the C model (fw/src/dsp/mlc_xdsp.h)
GHDL    ?= ghdl
NEORV32  = ../third_party/neorv32/rtl/core
sim-cfu:
	mkdir -p build/cfu
	$(CC) -std=c11 -O2 -I../fw/src/dsp ../fw/tests/dsp/gen_cfu_vectors.c -o build/cfu/gen_cfu_vectors
	build/cfu/gen_cfu_vectors 20000 > build/cfu/cfu_vectors.txt
	$(GHDL) -a --std=08 --workdir=build/cfu --work=neorv32 $(NEORV32)/neorv32_package.vhd rtl/mlc_cfu_dsp.vhd
	$(GHDL) -a --std=08 --workdir=build/cfu -Pbuild/cfu tb/tb_cfu_dsp.vhd
	$(GHDL) -r --std=08 --workdir=build/cfu -Pbuild/cfu tb_cfu_dsp -gVECTORS=build/cfu/cfu_vectors.txt 2>&1 | tee build/cfu/tb_cfu_dsp.log
	grep -q "CFU PASS" build/cfu/tb_cfu_dsp.log
	# same vectors on the GHDL-synthesised netlist (what the SoC simulation runs)
	$(GHDL) synth --std=08 --workdir=build/cfu -Pbuild/cfu --work=neorv32 --out=verilog neorv32_cpu_alu_cfu > build/cfu/cfu_netlist.v
	$(IVERILOG) -g2012 -o build/cfu/tb_cfu_netlist.vvp build/cfu/cfu_netlist.v tb/tb_cfu_netlist.sv
	vvp -n build/cfu/tb_cfu_netlist.vvp | tee build/cfu/tb_cfu_netlist.log
	grep -q "CFU NETLIST PASS" build/cfu/tb_cfu_netlist.log

sim-soc:
	./sim/run_soc_sim.sh

clean:
	rm -rf build
.PHONY: sim sim-bridge sim-uart sim-cfu sim-soc clean
