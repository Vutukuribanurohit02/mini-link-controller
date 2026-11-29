#!/usr/bin/env bash
# Full-system simulation: firmware (fw/app/boot, SIM=1) running on NEORV32 + bridge + UART v2.
#   hw/sim/run_soc_sim.sh                  # uses the UART in hw/ext/fpga-portfolio
#   UART_DIR=/path/to/rtl hw/sim/run_soc_sim.sh
# Needs: ghdl (>= 4, with synth), iverilog, riscv-none-elf-gcc on PATH. Takes ~40 minutes.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
UART_DIR="${UART_DIR:-$ROOT/hw/ext/fpga-portfolio/project1-uart/rtl}"
B="$ROOT/hw/sim/build"
mkdir -p "$B/ghdl"

echo "== firmware (SIM=1 IMEM image)"
make -s -C "$ROOT/fw/app/boot" clean_all >/dev/null
make -s -C "$ROOT/fw/app/boot" SIM=1 image

echo "== NEORV32 -> Verilog (ghdl synth, BOOT_MODE=2)"
rm -rf "$B/ghdl"/*
for f in "$ROOT"/third_party/neorv32/rtl/core/*.vhd; do
    [ "$(basename "$f")" = "neorv32_imem_image.vhd" ] && continue
    [ "$(basename "$f")" = "neorv32_cpu_alu_cfu.vhd" ] && continue     # replaced by mlc_cfu_dsp.vhd
    ghdl -i --std=08 --workdir="$B/ghdl" --work=neorv32 "$f"
done
ghdl -i --std=08 --workdir="$B/ghdl" --work=neorv32 "$ROOT/hw/rtl/mlc_cfu_dsp.vhd"
ghdl -i --std=08 --workdir="$B/ghdl" --work=neorv32 "$ROOT/fw/app/boot/neorv32_imem_image.vhd"
ghdl -i --std=08 --workdir="$B/ghdl" "$ROOT/hw/rtl/neorv32_mlc.vhd"
ghdl -m --std=08 --workdir="$B/ghdl" -P"$B/ghdl" neorv32_mlc >/dev/null
ghdl synth --std=08 --workdir="$B/ghdl" -P"$B/ghdl" -gBOOT_MODE=2 --out=verilog neorv32_mlc \
    > "$B/neorv32_mlc.v" 2> "$B/ghdl_synth.log"

echo "== Icarus compile"
UART_SRCS=$(ls "$UART_DIR"/*.sv | grep -v -e '_tb\.sv$' -e 'nexys_uart_top\.sv$')
iverilog -g2012 -DMLC_GHDL_NETLIST -s tb_mlc_soc -o "$B/soc.vvp" \
    "$B/neorv32_mlc.v" "$ROOT/hw/rtl/xbus2apb_bridge.sv" $UART_SRCS \
    "$ROOT/hw/rtl/mlc_top.sv" "$ROOT/hw/sim/tb_mlc_soc.sv"

echo "== run"
python3 "$ROOT/hw/sim/link_vectors.py" gen "$B/soc_link_in.hex"
python3 "$ROOT/hw/sim/link_vectors.py" gen-update "$B" "$ROOT/fw/app/boot/elf.bin"
(cd "$ROOT/hw/sim" && stdbuf -oL vvp -n "$B/soc.vvp") | tee "$B/soc.log"
python3 "$ROOT/hw/sim/link_vectors.py" check "$B/soc_link_out.hex" | tee -a "$B/soc.log"
python3 "$ROOT/hw/sim/link_vectors.py" check-update "$B/soc_ldr_out.hex" | tee -a "$B/soc.log"
grep -q "SOC PASS" "$B/soc.log"
grep -q "LINK PASS" "$B/soc.log"
grep -q "UPDATE PASS" "$B/soc.log"
