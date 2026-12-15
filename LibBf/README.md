# LibBf

**Version:** `1.0.0-rc.1` (vendored Bellard `libbf`) | **CMake Target:** `LibBf`

Vendored arbitrary-precision IEEE-754 floating-point library by Fabrice Bellard (<https://bellard.org/libbf/>), used by `EzCore`'s `FlexFloat` for exact compile-time floating-point constant folding and representation across `f32`/`f64`/extended precisions.

## How it works
- Pure C implementation compiled into `LibBf` and linked by `EzCore`.
- Eliminates host-FPU rounding drift when cross-compiling floating-point literals and constant expressions.

## Tests
Exercised indirectly via `EzMirTestSuite` (`T_MirPeepholePass`, `T_MirVerifierPass`, `T_Operand`) and `EzCompilerEndToEndTests` (float arithmetic & `bench_matmul`).
