# LibBf (`LibBF`)

**Version:** `1.0.0-rc.1` (vendored Fabrice Bellard `libbf`) | **CMake Target:** `LibBF` (C99 shared library via `EzCMK_ConfigureLib`, `LIMB_LOG2=64`)

`LibBf/` vendors Fabrice Bellard's arbitrary-precision IEEE-754 floating-point engine (<https://bellard.org/libbf/>) and backs `EzCore`'s `FlexFloat` (`EzCore/include/FlexNumber/LibBFWrapper.h`).

---

## Why EzPacker Does Not Fold Floats on the Host FPU

Using native C++ `float` or `double` inside a cross-compiler introduces host rounding-mode drift, NaN-payload discrepancies, subnormal flush differences, and inability to fold 128-bit IEEE-754 `f128` literals deterministically across Windows, Linux, x86-64, and ARM hosts. `LibBF` evaluates every compile-time float literal and constant fold in pure integer limbs (`64-bit` limb configuration) with exact IEEE-754 rounding and status flags.

## Source Layout

- **`include/libbf.h` & `src/libbf.c`** — Arbitrary-precision binary floating-point representation (`bf_t`), exact decimal-to-binary / binary-to-decimal string parsing and formatting, and arithmetic (`add`, `sub`, `mul`, `div`, `sqrt`, `fma`, comparisons).
- **`include/softfp.h`, `include/softfp_template.h`, `include/softfp_template_icvt.h`, `src/softfp.c`** — Bit-exact IEEE-754 `f32` / `f64` / `f128` software floating-point routines and integer/float conversions.
- **`include/cutils.h`, `include/list.h`, `src/cutils.c`** — Minimal C99 utility macros and list primitives so `LibBF` has zero internal dependencies.

## Verification

Exercised through `EzCore` (`T_FlexNumber`), `EzMirTestSuite` (`T_Operand`, `T_MirPeepholePass`, `T_MirVerifierPass`), and `EzCompilerEndToEndTests` (floating-point arithmetic and `bench_matmul`).
