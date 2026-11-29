#!/usr/bin/env python3
"""Check that the update loader can really run while instruction memory is rewritten.

1. Compile fw/platform/neorv32/mlc_loader.c exactly as the firmware does (rv32imc, -O2) and check
   the object: every byte of code and data is in the RAM-resident section ".data.mlc_ldr" (no
   .text, .rodata, .bss or other .data), and every relocation points into that section, i.e. the
   loader calls nothing and reads nothing that lives in instruction memory (no memcpy, no tables,
   no string constants, no globals).
2. If main.elf is given: mlc_loader_enter is linked into data RAM (>= 0x80000000).
usage: check_loader.py [path/to/main.elf]
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CC = os.environ.get("RISCV_PREFIX", "riscv-none-elf-") + "gcc"
OBJDUMP = os.environ.get("RISCV_PREFIX", "riscv-none-elf-") + "objdump"
SECTION = ".data.mlc_ldr"


def run(cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


def main():
    errors = []
    with tempfile.TemporaryDirectory() as d:
        obj = os.path.join(d, "mlc_loader.o")
        run([CC, "-march=rv32imc_zicsr_zifencei", "-mabi=ilp32", "-O2", "-std=gnu11", "-Wall", "-Wextra",
             "-I", os.path.join(ROOT, "fw/platform/neorv32"), "-I", os.path.join(ROOT, "fw/src/update"),
             "-c", os.path.join(ROOT, "fw/platform/neorv32/mlc_loader.c"), "-o", obj])
        sections = run([OBJDUMP, "-h", obj])
        for m in re.finditer(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)", sections, re.M):
            name, size = m.group(1), int(m.group(2), 16)
            if size and name != SECTION and not name.startswith((".comment", ".note", ".riscv.attributes")):
                errors.append(f"section {name} has {size} bytes: the loader must live only in {SECTION}")
        loader_size = sum(int(m.group(2), 16) for m in re.finditer(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)", sections, re.M)
                          if m.group(1) == SECTION)
        relocs = run([OBJDUMP, "-r", obj])
        current = None
        n_rel = 0
        for line in relocs.splitlines():
            h = re.match(r"RELOCATION RECORDS FOR \[(.+)\]:", line)
            if h:
                current = h.group(1)
                continue
            r = re.match(r"^[0-9a-f]+\s+(\S+)\s+(\S+)", line)
            if not r or current is None or r.group(1) == "TYPE":
                continue
            rtype, target = r.group(1), r.group(2)
            if current.startswith(".debug") or rtype in ("R_RISCV_RELAX", "R_RISCV_ALIGN"):
                continue
            n_rel += 1
            if not (target.startswith(SECTION) or target.startswith(".L") or target in ("ldr_init", "ldr_feed", "ldr_reply",
                    "ldr_handle", "ldr_crc16", "ldr_crc32_image", "ldr_tx_stuffed", "ldr_get32", "mlc_loader_enter")):
                errors.append(f"relocation {rtype} in {current} -> {target}: refers to something outside the loader")
        print(f"loader object: {loader_size} bytes in {SECTION}, {n_rel} relocations, all internal" if not errors else "")
    if len(sys.argv) > 1:
        syms = run([OBJDUMP, "-t", sys.argv[1]])
        m = re.search(r"^([0-9a-f]{8}) .*\smlc_loader_enter$", syms, re.M)
        if not m:
            errors.append("mlc_loader_enter not found in the ELF")
        else:
            addr = int(m.group(1), 16)
            print(f"mlc_loader_enter at 0x{addr:08x} ({'data RAM' if addr >= 0x80000000 else 'INSTRUCTION MEMORY'})")
            if addr < 0x80000000:
                errors.append("mlc_loader_enter is linked into instruction memory")
    for e in errors:
        print("FAIL:", e)
    print("LOADER CHECK", "FAIL" if errors else "PASS")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
