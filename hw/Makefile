# RTL unit simulation with Icarus Verilog. `make sim` exits non-zero on failure (used by CI).
IVERILOG ?= iverilog
sim: build/tb_xbus2apb.vvp
	vvp -n $< | tee build/tb_xbus2apb.log
	grep -q "TB PASS" build/tb_xbus2apb.log

build/tb_xbus2apb.vvp: rtl/xbus2apb_bridge.sv tb/tb_xbus2apb.sv
	mkdir -p build
	$(IVERILOG) -g2012 -Wall -o $@ $^

clean:
	rm -rf build
.PHONY: sim clean
