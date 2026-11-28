# -----------------------------------------------------------------------------
# Non-project Vivado build for mlc_top on the Nexys A7-100T.
#   cd hw/vivado && vivado -mode batch -source build.tcl
# Outputs (hw/vivado/out/): mlc_top.bit, utilization/timing/power reports, checkpoints.
# -----------------------------------------------------------------------------
set part     xc7a100tcsg324-1
set top      mlc_top
set here     [file normalize [file dirname [info script]]]
set root     [file normalize $here/../..]
set neorv32  $root/third_party/neorv32/rtl/core
set uart_dir $root/hw/ext/fpga-portfolio/project1-uart/rtl
set out      $here/out
file mkdir $out

# ---- NEORV32 (VHDL-2008, library neorv32) ----
foreach f [glob $neorv32/*.vhd] {
    # the example CFU is replaced by the project's Q15 DSP unit (same entity name)
    if {[file tail $f] eq "neorv32_cpu_alu_cfu.vhd"} { continue }
    read_vhdl -vhdl2008 -library neorv32 $f
}
read_vhdl -vhdl2008 -library neorv32 $root/hw/rtl/mlc_cfu_dsp.vhd
read_vhdl -vhdl2008 $root/hw/rtl/neorv32_mlc.vhd

# ---- SystemVerilog: bridge, link UART (Project 1 v2), top ----
read_verilog -sv $root/hw/rtl/xbus2apb_bridge.sv
foreach f [glob -nocomplain $uart_dir/*.sv] {
    # testbenches and the Project 1 board top are not part of this design
    if {[string match *_tb.sv $f] || [string match *nexys_uart_top.sv $f]} { continue }
    read_verilog -sv $f
}
read_verilog -sv $root/hw/rtl/mlc_top.sv
read_xdc $here/mlc_nexys_a7.xdc

# ---- flow ----
synth_design -top $top -part $part -generic BOOT_MODE=0
write_checkpoint -force $out/post_synth.dcp
report_utilization -file $out/utilization_synth.rpt

opt_design
place_design
phys_opt_design
route_design
write_checkpoint -force $out/post_route.dcp

report_utilization -hierarchical -file $out/utilization_hier.rpt
report_utilization               -file $out/utilization.rpt
report_timing_summary -max_paths 20 -report_unconstrained -file $out/timing_summary.rpt
report_power                     -file $out/power.rpt
report_drc                       -file $out/drc.rpt

# Fail loudly if timing is not met
set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "INFO: worst negative slack (setup) = $wns ns"
if {$wns < 0} {
    puts "ERROR: timing not met (WNS = $wns ns). See $out/timing_summary.rpt"
    exit 1
}

write_bitstream -force $out/$top.bit
puts "INFO: bitstream written to $out/$top.bit"
