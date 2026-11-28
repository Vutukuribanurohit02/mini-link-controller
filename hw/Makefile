# RTL unit simulations with Icarus Verilog (iverilog -g2012). Each target exits non-zero on failure.
#   make sim        - all simulations
#   make sim-bridge - XBUS -> APB bridge
#   make sim-uart   - UART/APB v2 against docs/uart_v2_spec.md
#   make sim-soc    - full system: NEORV32 + bridge + UART v2 running fw/app/boot (~3 min)
#                     (override UART_RTL to point at a work-in-progress copy)
IVERILOG ?= iverilog
UART_DIR ?= ext/fpga-portfolio/project1-uart/rtl
UART_RTL ?= $(UART_DIR)/uart_apb.sv $(UART_DIR)/baud_gen.sv $(UART_DIR)/uart_tx.sv \
            $(UART_DIR)/uart_rx.sv $(wildcard $(UART_DIR)/*fifo*.sv)

sim: sim-bridge sim-uart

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

sim-soc:
	./sim/run_soc_sim.sh

clean:
	rm -rf build
.PHONY: sim sim-bridge sim-uart sim-soc clean
