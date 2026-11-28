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
| 2.5 (unused macro) | `MLC_STUFF_MAX_ENCODED` | Part of the public buffer-sizing contract, used by callers and tests outside the analysed TU. |
