cmake_minimum_required(VERSION 3.20)
project(mini_link_controller C ASM)

# MLC_TARGET selects where the code runs:
#   host : native gcc, sanitizers on, fastest edit/test loop
#   qemu : riscv-none-elf-gcc, same ISA/ABI as the FPGA build, run under qemu-system-riscv32
set(MLC_TARGET "host" CACHE STRING "host | qemu")
set_property(CACHE MLC_TARGET PROPERTY STRINGS host qemu)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)

# Strict warnings apply to project code only (not Unity / FreeRTOS / NEORV32 sources).
set(MLC_WARNINGS
    -Wall -Wextra -Wpedantic -Werror
    -Wconversion -Wsign-conversion -Wshadow -Wcast-qual -Wcast-align
    -Wstrict-prototypes -Wmissing-prototypes -Wundef -Wdouble-promotion
    -Wswitch-default -Wswitch-enum -fno-common)

# ---- Project libraries -------------------------------------------------------
add_library(mlc_link STATIC src/link/mlc_crc.c src/link/mlc_crc_tables.c src/link/mlc_stuff.c src/link/mlc_frame.c src/link/mlc_link.c)
target_include_directories(mlc_link PUBLIC include src/link)
target_compile_options(mlc_link PRIVATE ${MLC_WARNINGS})

add_library(mlc_api STATIC src/api/mlc_api.c src/api/mlc_mgmt.c)
target_link_libraries(mlc_api PUBLIC mlc_link)
target_compile_options(mlc_api PRIVATE ${MLC_WARNINGS})

add_library(mlc_dsp STATIC src/dsp/mlc_fir.c src/dsp/mlc_fft.c src/dsp/mlc_fft_tables.c src/dsp/mlc_dsp_x.c)
target_include_directories(mlc_dsp PUBLIC include src/dsp)
target_compile_options(mlc_dsp PRIVATE ${MLC_WARNINGS})

# ---- Unity -------------------------------------------------------------------
add_library(unity STATIC ${TP}/Unity/src/unity.c)
target_include_directories(unity PUBLIC ${TP}/Unity/src tests)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_CONFIG_H)

# ---- Target-specific setup ---------------------------------------------------
option(MLC_SANITIZE "Host builds: AddressSanitizer + UBSan" ON)
if(MLC_TARGET STREQUAL "host")
    if(MLC_SANITIZE)
        set(MLC_SAN -fsanitize=address,undefined -fno-omit-frame-pointer)
    else()
        set(MLC_SAN "")
    endif()
    target_compile_options(mlc_link PRIVATE ${MLC_SAN})
    target_compile_options(mlc_dsp PRIVATE ${MLC_SAN})
    target_compile_options(mlc_api PRIVATE ${MLC_SAN})
    set(MLC_TEST_LINK ${MLC_SAN})
elseif(MLC_TARGET STREQUAL "qemu")
    add_library(qemu_platform STATIC platform/qemu_virt/start.S platform/qemu_virt/qemu_io.c)
    target_include_directories(qemu_platform PUBLIC platform/qemu_virt)
    target_compile_options(qemu_platform PRIVATE $<$<COMPILE_LANGUAGE:C>:${MLC_WARNINGS}>)
    target_compile_definitions(unity PUBLIC MLC_TARGET_QEMU)
    target_link_libraries(unity PUBLIC qemu_platform)
    set(MLC_TEST_LINK
        -T ${CMAKE_CURRENT_SOURCE_DIR}/platform/qemu_virt/link.ld
        -nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -Wl,--no-warn-rwx-segments)
    find_program(QEMU qemu-system-riscv32 REQUIRED)
else()
    message(FATAL_ERROR "Unknown MLC_TARGET '${MLC_TARGET}'")
endif()

# ---- Link simulator (test support, also used by tools/link_sweep) -----------
add_library(link_sim STATIC tests/sim/link_sim.c)
target_include_directories(link_sim PUBLIC tests/sim)
target_link_libraries(link_sim PUBLIC mlc_link)
target_compile_options(link_sim PRIVATE ${MLC_WARNINGS})
if(MLC_TARGET STREQUAL "host")
    target_compile_options(link_sim PRIVATE ${MLC_SAN})
endif()

# ---- Unit tests --------------------------------------------------------------
enable_testing()
function(mlc_add_test name)
    add_executable(${name} tests/unit/${name}.c)
    target_compile_options(${name} PRIVATE ${MLC_WARNINGS} -Wno-missing-prototypes)
    target_link_libraries(${name} PRIVATE mlc_api mlc_link mlc_dsp link_sim unity ${MLC_TEST_LINK} m)
    if(MLC_TARGET STREQUAL "host")
        target_compile_options(${name} PRIVATE ${MLC_SAN})
        add_test(NAME ${name} COMMAND ${name})
    else()
        add_test(NAME ${name}
                 COMMAND ${QEMU} -machine virt -cpu rv32 -m 16M -nographic -bios none
                         -monitor none -serial stdio -kernel $<TARGET_FILE:${name}>)
        set_tests_properties(${name} PROPERTIES TIMEOUT 300)
    endif()
endfunction()

mlc_add_test(test_crc)
mlc_add_test(test_stuff)
mlc_add_test(test_frame)
mlc_add_test(test_link)
mlc_add_test(test_dsp)
mlc_add_test(test_api)

# ---- C++17 wrapper test (host only) -----------------------------------------
if(MLC_TARGET STREQUAL "host")
    enable_language(CXX)
    add_executable(test_mlc_cpp tests/cpp/test_mlc_cpp.cpp)
    set_target_properties(test_mlc_cpp PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_mlc_cpp PRIVATE -Wall -Wextra -Wpedantic -Werror -Wconversion -Wshadow -fno-exceptions -fno-rtti ${MLC_SAN})
    target_link_libraries(test_mlc_cpp PRIVATE mlc_api ${MLC_SAN})
    add_test(NAME test_mlc_cpp COMMAND test_mlc_cpp)
endif()

# ---- Tools (host only) -------------------------------------------------------
if(MLC_TARGET STREQUAL "host")
    add_executable(link_sweep tools/link_sweep.c)
    target_link_libraries(link_sweep PRIVATE link_sim ${MLC_SAN})
endif()
