# EzCompiler

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzCompilerLib` (shared), `ezc` (CLI executable)

Main compiler driver (`ezc`), in-process EDG C/C++ frontend integration, multi-threaded pass pipeline orchestration, telemetry, and object/executable emission.

## Sub-Components

### 1. CLI & Driver Context (`CommandLineOptions.h`, `DriverContext.h`, `TargetResolver.h`)
- **Problem:** Users and build systems pass diverse flags (`-O0/-O1/-O2/-Os`, `-j N`, `--target`, `-ffreestanding`/`-fhosted`, `-g/-g1/-g2`, `--debug-format`, `--emit-mir`, `--ezprot-profile`, `-I`, `-D`, `--time-passes`, `--dump-pipeline-json`) that must resolve consistently into a target backend, include paths, and pipeline config.
- **How it works:**
  - `CommandLineOptions`: Parses and validates CLI flags (propagates `EZPACKER_VERSION_STRING` for `--version`).
  - `DriverContext`: Holds the active `SourceManager`, `DiagnosticCollector`, and resolved options.
  - `TargetResolver`: Maps `TargetTriple` + subtarget extensions to the registered `EzTargets` `TargetDesc` and `TargetBinaryDesc`.

### 2. Frontend Abstraction & In-Process EDG C/C++ Frontend (`FrontendAdapter.h`, `CFrontend/`)
- **1.0 Scope:** Full **ISO C11** (freestanding & hosted, verified on 250k+ LOC `sqlite3.c` + YARPGen + 20 `EzMusl` tests). **C++20 is experimental** in `1.0` (`--c++20 --g++` parsing, POD `class`/struct, `namespace`, `constexpr`, references, default args, `extern "C"`; full Itanium/MSVC mangling, vtables, RAII destructors, and C++ exceptions are planned for `1.1.0`).
- **Problem:** Compiling real-world C11/C++ code (including the 250k+ LOC SQLite amalgamation and GNU extensions) requires full preprocessor, macro, type-checking, and AST support without shelling out to an external frontend.
- **How it works:**
  - `FrontendAdapter` / `CFrontendAdapter`: Pluggable interface allowing `.mir` (via `MirParser`) and `.c`/`.cpp` (via EDG) to feed the same `MirBuilderContext`.
  - `EdgWrapper`: Runs `edg_frontend` in-process, wiring freestanding (`include/freestanding/`) or hosted (`EzMusl` + `EzMusl/compat_include/`) include paths and target ABI macros (`__x86_64__`, `_WIN64`, etc.).
  - `EdgTypeMapper`: Translates EDG IL types (scalars, structs/unions with alignment/padding, bitfields, arrays, function pointers, vectors) into `MirTypeTable` entries and `DebugType` descriptors.
  - `EdgFrontendAdapter` & `EdgFunctionLowerer`: Lowers EDG IL declarations, global initializers (including sparse designated `ck_init_repeat` arrays and `patchLocalConstantAddresses` for local-pointer aggregates), and function bodies to MIR. Handles GNU statement expressions (`enk_statement` / `stmk_stmt_expr_result`), VLAs and `__builtin_alloca` (`DALLOC`), short-circuit `&&`/`||`/`!` (`i32` result), small-struct (`<= 8` B) value returns, large-struct (`> 8` B) hidden `__sret` ABI lowering, and full `MirDebugMetadata` emission using real EDG `source_file_for_seq` line numbers.

### 3. Parallel Compilation Pipeline (`CompilationPipeline.h`)
- **Problem:** Running optimization and backend passes sequentially bottlenecks on large translation units, while naive multi-threading causes non-deterministic symbol/object output or excessive heap contention.
- **How it works:**
  1. Runs module-level `MirInlinerPass` (`-O1`: `25/100`; `-O2`: `45/180/800` instruction budgets) + optional `EzProtector` MIR/virtualizer passes.
  2. Sorts functions by instruction count (Longest Processing Time first) and dispatches them across `EzCore::Concurrency::ThreadPool` (`-j N`). Each worker owns a 1 MB PMR scratch arena and executes Mem2Reg -> SSA -> GVN -> LoopRotate -> LICM -> IVSR -> Peephole -> CFG Simplify -> Legalizer -> ABI Lowerer -> ISel -> Coalescer -> LinearScan RA -> Target Peephole -> Block Layout -> Frame Lowerer, preserving CFG analysis selectively between passes.
  3. Collects per-function results in deterministic declaration order so `-j1`, `-j2`, `-j4`, and `-j8` emit bit-for-bit identical object files.

### 4. Protector Runtime Builder (`ProtectorRuntimeBuilder.h`)
- **Problem:** When `--ezprot-profile` is enabled, protected code references VM interpreter / integrity-check runtime helpers that must match the target triple and protection policy.
- **How it works:** Coordinates `EzProtector`'s runtime metadata/stub generation and wires the compiled runtime archive into the link step.

### 5. Telemetry & Pipeline Dumper (`PipelineTelemetry.h`)
- **Problem:** Diagnosing compile-time regressions or inspecting how a specific pass transformed a function requires structured, per-pass timings and IR snapshots.
- **How it works:** Records microsecond wall-clock timings per pass (`--time-passes`) and serializes pass-by-pass MIR snapshots, CFG, liveness, stack frames, and diagnostics to JSON (`--dump-pipeline-json`), directly powering the `web/` Explorer Workbench.

### 6. Emission Engine (`EmissionEngine.h`)
- **Problem:** Final lowered MIR functions, global data, debug metadata, and unwind tables must be encoded into an object file and optionally linked into a runnable binary.
- **How it works:** Instantiates the target's `GenericCodeEmitter`, feeds all functions/globals + `MirDebugMetadata` into `EzCodeEmitter` (`Elf64Writer` or `CoffWriter`), writes `.o`/`.obj`, and invokes `ez-ld` when executable output is requested.

## Quick Usage
```bash
# Compile hosted C11 to object file at -O2 using 4 worker threads
ezc --hosted -O2 -j 4 input.c -o output.obj

# Freestanding ELF64 with DWARF v5 debug info
ezc -ffreestanding -O2 -g --target x86_64-unknown-linux-gnu kernel.c -o kernel.o

# Dump lowered MIR or pass-by-pass JSON telemetry
ezc -O0 --emit-mir input.c
ezc -O2 --time-passes --dump-pipeline-json trace.json input.c -o output.obj
```

## Tests
- `tests/EzCompilerTestSuite` (9 tests): `T_CFrontendAdapter`, `T_CFrontendEndToEnd`, `T_CommandLineParser`, `T_DebugInfoEmission`, `T_EdgFrontend`, `T_EndToEndCompilation`, `T_OptimizationPipeline`, `T_TargetResolver`, `T_VerificationPipeline`.
- `tests/EzCompilerEndToEndTests`: 47 runtime E2E tests (Win64 + SysV + ELF validation + Hosted C11 + Musl + Exceptions + SIMD).
- `tests/YarpgenDifferentialTests`: 5 differential fuzz/stress suites vs GCC.
- `tests/SqliteTestHarness`: SQLite 3.54 amalgamation (`sqlite3.c`) build, determinism (`-j1` vs `-j4`), and runtime verification.

```bash
ctest --test-dir build -R "^T_(CFrontend|Compiler|DebugInfoEmission|EdgFrontend)|EzCompilerEndToEnd|EzCompilerYarpgen|SqliteAmalgamation" --output-on-failure
```
