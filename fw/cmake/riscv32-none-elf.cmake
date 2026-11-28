# Cross toolchain: xPack riscv-none-elf-gcc (https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack)
# Usage: cmake -S fw -B build/qemu -DMLC_TARGET=qemu -DCMAKE_TOOLCHAIN_FILE=fw/cmake/riscv32-none-elf.cmake
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)

set(RISCV_PREFIX "riscv-none-elf-" CACHE STRING "Toolchain prefix (must be on PATH)")
set(CMAKE_C_COMPILER   ${RISCV_PREFIX}gcc)
set(CMAKE_ASM_COMPILER ${RISCV_PREFIX}gcc)
set(CMAKE_AR           ${RISCV_PREFIX}ar)
set(CMAKE_OBJCOPY      ${RISCV_PREFIX}objcopy)
set(CMAKE_SIZE         ${RISCV_PREFIX}size)

# Must match the NEORV32 configuration in hw/ (CPU_EXTENSION_RISCV_M/C = true).
set(MLC_ARCH_FLAGS "-march=rv32imc_zicsr_zifencei -mabi=ilp32 -mcmodel=medany")
set(CMAKE_C_FLAGS_INIT   "${MLC_ARCH_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS_INIT "${MLC_ARCH_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${MLC_ARCH_FLAGS}")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
