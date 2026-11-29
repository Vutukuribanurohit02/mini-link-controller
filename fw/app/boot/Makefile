# NEORV32 + FreeRTOS boot application for the Mini Link Controller.
#   make exe          -> neorv32_exe.bin (upload with the NEORV32 bootloader over UART0)
#   make SIM=1 image  -> neorv32_imem_image.vhd (IMEM image for full-system simulation)
ROOT          := $(abspath ../../..)
NEORV32_HOME  := $(ROOT)/third_party/neorv32
FREERTOS_HOME := $(ROOT)/third_party/FreeRTOS-Kernel
RISCV_PREFIX  ?= riscv-none-elf-

APP_SRC = main.c $(ROOT)/fw/platform/neorv32/uart_v2.c
APP_INC = -I . -I $(ROOT)/fw/platform/neorv32 -I $(ROOT)/fw/include
# link layer (pure C11, the same sources the host/QEMU unit tests use)
APP_SRC += $(wildcard $(ROOT)/fw/src/link/*.c)
APP_INC += -I $(ROOT)/fw/src/link
# public API + device app (Week 4)
APP_SRC += $(wildcard $(ROOT)/fw/src/api/*.c)
# firmware update over the link: RAM-resident loader
APP_SRC += $(ROOT)/fw/platform/neorv32/mlc_loader.c
APP_INC += -I $(ROOT)/fw/src/update
# build id reported by VERSION: first 8 hex digits of the git commit (0 outside git)
FW_ID := $(shell git -C $(ROOT) rev-parse --short=8 HEAD 2>/dev/null || echo 0)
USER_FLAGS += -DMLC_FW_ID=0x$(FW_ID)U
# DSP (Week 3) + on-target benchmark with the NumPy golden vectors
APP_SRC += $(wildcard $(ROOT)/fw/src/dsp/*.c) dsp_bench.c
APP_INC += -I $(ROOT)/fw/src/dsp -I $(ROOT)/fw/tests/dsp
# the SoC has the Q15 DSP custom instructions (hw/rtl/mlc_cfu_dsp.vhd)
USER_FLAGS += -DMLC_XDSP_HW
ASM_INC = -I .

# FreeRTOS kernel (static allocation only: no heap_x.c)
APP_SRC += $(wildcard $(FREERTOS_HOME)/*.c)
APP_INC += -I $(FREERTOS_HOME)/include
APP_SRC += $(FREERTOS_HOME)/portable/GCC/RISC-V/port.c $(FREERTOS_HOME)/portable/GCC/RISC-V/portASM.S
APP_INC += -I $(FREERTOS_HOME)/portable/GCC/RISC-V
# NEORV32 chip-specific port extension header
APP_INC += -I $(NEORV32_HOME)/sw/example/freeRTOS
ASM_INC += -I $(NEORV32_HOME)/sw/example/freeRTOS

# Must match hw/rtl/neorv32_mlc.vhd
MARCH  = rv32imc_zicsr_zifencei_zicntr
MABI   = ilp32
EFFORT = -O2
USER_FLAGS += -Wl,--defsym,__neorv32_rom_size=64k
USER_FLAGS += -Wl,--defsym,__neorv32_rom_base=0x00000000
USER_FLAGS += -Wl,--defsym,__neorv32_ram_size=64k
USER_FLAGS += -Wl,--defsym,__neorv32_ram_base=0x80000000
# NEORV32 headers need GNU inline asm; project modules are also built as strict C11 by CMake
USER_FLAGS += -std=gnu11 -Wall -Wextra

ifeq ($(SIM),1)
USER_FLAGS += -DMLC_SIM
endif

include $(NEORV32_HOME)/sw/common/common.mk
