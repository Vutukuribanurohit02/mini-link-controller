# MISRA-style discipline

Not a certified MISRA C:2012 compliance claim. The project follows a MISRA-inspired subset,
checked by `cppcheck --addon=misra` in CI and by strict GCC warnings (`-Werror -Wconversion
-Wsign-conversion -Wshadow -Wstrict-prototypes ...`).

House rules:
- C11, fixed-width types, no dynamic allocation outside FreeRTOS static objects, no recursion.
- Single exit point per function, every `if/else if` chain ends in `else`, every `switch` has `default`.
- All pointer arguments checked; errors returned as `mlc_status_t`, never silently ignored (`(void)` casts are explicit).
- Unsigned constants carry a `U` suffix and match the width of the variable they meet.

## Documented deviations (`fw/misra_suppressions.txt`)

| Rule | Where | Justification |
|---|---|---|
| 8.7 (external linkage used in one TU) | link library API (crc, stuff, frame, link) | Functions are the public library interface; they gain more callers as tasks are added. Re-evaluate at M4. |
| 10.1 (shift of a signed operand) | `fw/src/dsp/mlc_fft.c`, `mlc_q15.h` | `>>` on a signed Q15/Q30 value is the fixed-point rescaling step. GCC (the only compiler used for this code, host and RV32) defines it as an arithmetic shift (GCC manual, "Integers implementation"). Replacing it with `/` would change the rounding of negative values. Confined to the DSP files; covered by golden-vector tests on host and RV32. |
| 10.1 | `fw/src/dsp/mlc_xdsp.h` | Same fixed-point shift/rounding as above, in the C model of the custom instructions. |
| 2.7 (unused parameter) | `fw/src/dsp/mlc_xdsp.h` | With `MLC_XDSP_HW` the intrinsics pass their parameters to inline assembly as operands; cppcheck does not parse asm operand lists. |
| 19.2 (union) | `fw/src/dsp/mlc_dsp_x.h` | The FIR delay line is read as packed 32-bit pairs (one `lw` feeds one `dmac`) and written as Q15 samples. GCC defines union type punning; a copy through `memcpy` would cost a call or byte loads per pair on RV32. Confined to one type; covered by bit-exactness tests against the reference FIR. |
| 11.5 (cast from `void *`) | `fw/src/api/mlc_api.c` (`on_tx`, `on_deliver`) | The link engine is a reusable C library, so its callbacks take a `void *ctx`. The API layer always registers its own `mlc_handle_t` as that context, so the cast back is to the original type. Two call sites, both covered by the API unit tests. |
| 2.5 (unused macro) | `MLC_STUFF_MAX_ENCODED` | Part of the public buffer-sizing contract, used by callers and tests outside the analysed TU. |
