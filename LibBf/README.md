# LibBf

**Version:** `1.0.0-rc.1` (vendored Bellard `libbf`) | **CMake Target:** `LibBf` (static library)

Vendored arbitrary-precision IEEE-754 floating-point library by Fabrice Bellard (<https://bellard.org/libbf/>), backing `EzCore`'s `FlexFloat`.

## Problem It Solves
Using the host CPU's native `float`/`double` for compile-time literal parsing and constant folding causes subtle cross-compilation bugs (x87 extended-precision drift, missing subnormal/NaN-payload fidelity, host rounding-mode leaks, and lack of arbitrary-precision support).

## Sub-Components
- **`libbf.c` / `libbf.h`**: Core arbitrary-precision binary floating-point arithmetic (add, sub, mul, div, sqrt, exact decimal<->binary string conversion, IEEE-754 rounding modes).
- **`softfp.c` / `softfp.h` / `softfp_template*.h`**: Exact IEEE-754 single/double/quad soft-float operations and integer<->float conversions matching hardware rounding and exception flags bit-for-bit.
- **`cutils.c` / `cutils.h` / `list.h`**: Standalone C utility macros and intrusive list helpers keeping `LibBf` completely dependency-free.

## Tests
Exercised via `EzCore` (`T_FlexNumber`), `EzMirTestSuite` (`T_MirPeepholePass`, `T_MirVerifierPass`, `T_Operand`), and `EzCompilerEndToEndTests` (float arithmetic & `bench_matmul`).
