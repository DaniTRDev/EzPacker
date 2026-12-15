# EzCompiler

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzCompilerLib` (shared), `ezc` (CLI executable)

Main compiler driver (`ezc`), EDG C/C++ frontend integration, multi-threaded pass pipeline orchestration, and object/executable emission.

## What it does
- **CLI & Options (`CommandLineOptions`):** Parses `-O0/-O1/-O2/-Os`, `-j <N>`, `--target <triple>`, `-ffreestanding` / `-fhosted`, `-g/-g1/-g2`, `--debug-format dwarf|codeview`, `--emit-mir`, `--ezprot-profile <profile>`, `-I`, `-D`, `-o`, `--time-passes`, `--dump-pipeline-json`.
- **C/C++ Frontend (`CFrontend/`):**
  - Embeds `edg_frontend` in-process (`EdgWrapper`, `EdgFrontendAdapter`, `EdgTypeMapper`, `EdgFunctionLowerer`).
  - Supports freestanding C11 (bundled headers in `include/freestanding/`) and hosted C11 (`EzMusl` headers + `EzMusl/compat_include/`).
  - Handles GNU statement expressions (`({ ... })`), VLAs / `__builtin_alloca` (`DALLOC`), sparse designated initializers (`ck_init_repeat`), local-pointer aggregate initializers, small-struct (`<= 8` B) and large-struct (`> 8` B `__sret`) returns, short-circuit `&&`/`||`/`!` lowering, and full `MirDebugMetadata` emission.
- **Compilation Pipeline (`CompilationPipeline`):**
  - Module-level `MirInlinerPass` (`-O1`: 25/100; `-O2`: 45/180/800).
  - Parallel per-function worker pool (LPT instruction-count scheduling, 1 MB worker PMR arenas, selective CFG preservation) running Mem2Reg, SSA, GVN, LICM, LoopRotate, IVSR, Peephole, CFG Simplify, Legalizer, ABI Lowerer, ISel, Coalescer, Register Allocator, Frame Lowerer.
  - Optional `EzProtector` MIR/runtime protection stages (`--ezprot-profile`).
- **Emission (`EmissionEngine`):** Drives `EzCodeEmitter` to write ELF64 `.o` or PE/COFF `.obj` (and invokes `ez-ld` when linking executables).

## Quick Usage
```bash
# Compile hosted C11 to object file at -O2 using 4 worker threads
ezc --hosted -O2 -j 4 input.c -o output.obj

# Freestanding ELF64 with DWARF v5 debug info
ezc -ffreestanding -O2 -g --target x86_64-unknown-linux-gnu kernel.c -o kernel.o

# Dump lowered MIR
ezc -O0 --emit-mir input.c
```

## Tests
- `tests/EzCompilerTestSuite` (9 tests): `T_CFrontendAdapter`, `T_CFrontendEndToEnd`, `T_CommandLineParser`, `T_DebugInfoEmission`, `T_EdgFrontend`, `T_EndToEndCompilation`, `T_OptimizationPipeline`, `T_TargetResolver`, `T_VerificationPipeline`.
- `tests/EzCompilerEndToEndTests`: 47 runtime E2E tests (Win64 + SysV + ELF validation + Hosted C11 + Musl + Exceptions + SIMD).
- `tests/YarpgenDifferentialTests`: 5 differential fuzz/stress suites vs GCC.
- `tests/SqliteTestHarness`: SQLite 3.54 amalgamation (`sqlite3.c`) build, determinism (`-j1` vs `-j4`), and runtime verification.

```bash
ctest --test-dir build -R "^T_(CFrontend|Compiler|DebugInfoEmission|EdgFrontend)|EzCompilerEndToEnd|EzCompilerYarpgen|SqliteAmalgamation" --output-on-failure
```
