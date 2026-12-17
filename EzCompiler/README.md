# EzCompiler (`ezc`)

**Version:** `1.0.0` | **CMake Targets:** `EzCompilerLib` (shared library), `ezc` (CLI executable)

`EzCompiler` is EzPacker's top-level compiler driver (`ezc`). It integrates the in-process **EDG C11 / experimental C++20 frontend** and the `.mir` parser, orchestrates the deterministic `-j N` middle-end and backend pass pipeline, drives parallel `CodeSection` object emission, exports pass-by-pass JSON telemetry for the `web/` Explorer, and coordinates self-protected executable builds via `ProtectorRuntimeBuilder`.

---

## Deterministic LPT Parallel Pipeline (`-j N`)

![Deterministic Parallel Pipeline](../docs/assets/parallel-pipeline.svg)

When `!ezprotActive`, `jobs != 1`, and a module defines `>= 2` functions:
1. **Module Pre-Pass:** `MirInlinerPass` runs once at `-O1` (`25/100` insts) or `-O2` (`45/180/800` insts; skipped at `-O0` and `-Os`).
2. **Worker Clamping & LPT Sort:** Active workers clamp to $\min(\text{jobs}, M, \max(1, \lfloor \text{totalInsts} / 500 \rfloor))$ so tiny files pay zero thread overhead. Functions are sorted descending by instruction count (`std::stable_sort`) so heavy functions start first.
3. **Isolated Per-Worker Arenas:** Each `ThreadPool` worker binds its own `std::pmr::monotonic_buffer_resource`, private `MirPassManager` instances, and private `WorkerBackendInstances` (`ISel`, `AddressingModeMatcher`, `Legalizer`, `FrameLowerer`, `RegisterAllocator`).
4. **Declaration-Order Merge & Parallel Encoding:** Buffered `diagBuffers[i]` and `telemetryBuffers[i]` flush in `0 .. M-1` order, and `EmissionEngine` encodes per-function `CodeSection`s in parallel (`jobs >= 2`) before concatenating them deterministically.

---

## Complete `ezc` CLI Reference (`CommandLineOptions.cpp`)

| Option | Description |
| :--- | :--- |
| `<input>` | Input `.c`, `.i`, `.cpp`, `.cc`, `.cxx`, `.C`, or `.mir` source file |
| `-o`, `--output <path>` | Output path (`.o`/`.obj` by default; linked protected binary when `--ezprot-profile` is active) |
| `--target <triple>` | Target triple (`x86_64-pc-windows-msvc`, `x86_64-unknown-linux-gnu`, `riscv64-unknown-linux-gnu`) |
| `-O0`, `-O1`, `-O2`, `-Os` | Optimization level (`-Os` runs the `-O1` per-function pipeline without module inlining) |
| `-j`, `--jobs <N>` | Worker threads (`0` = hardware concurrency, `1` = serial; bit-for-bit deterministic) |
| `-fhosted`, `--hosted` | Inject staged `EzMusl` (`musl-compat` + `musl`) C11/POSIX headers |
| `-ffreestanding`, `--freestanding` | Freestanding mode (default; injects bundled `include/freestanding/` headers) |
| `-nostdlib`, `--nostdlib` | Suppress standard include injection |
| `-I`, `--include-directory <dir>` | Append user header search directory |
| `-D`, `--define-macro <NAME[=VAL]>` | Define preprocessor macro |
| `-g`, `--debug-info`, `-g0`, `-g1`, `-g2` | Debug info level (`-g`/`-g2` full line tables + local frame vars; `-g1` line tables only) |
| `--debug-format <auto\|dwarf\|dwarf5\|codeview>` | Override debug format (`auto` picks DWARF v5 for ELF64, CodeView CV8 for PE/COFF) |
| `--emit-mir` | Stop after Stage 1 (Middle-End SSA) and print generic MIR to stdout |
| `--emit-legalized-mir` | Stop after Stage 2 (`MirLegalizerPass`) and print legalized MIR to stdout |
| `--emit-lowered-mir` / `-S` | Stop after Stage 3 (`TargetLowering`) and print lowered MIR or assembly listing to stdout |
| `--ezprot-profile <light\|balanced\|maximum>` | Run `EzProtector` MIR pipeline, self-protect the 5 C runtime units, and link via `ez-ld` |
| `--ezprot_debug` | Run post-protection `MirVerifierPass` and print `ProtectionDebugInfo` report to stderr |
| `-mattr <+feat,-feat>`, `--target-feature`, `-m<feat>` | Toggle target ISA extensions (e.g. `-mavx2`, `-mattr=+zba,+zbb`) |
| `-fPIC`, `--rtti`, `--no-rtti` / `-fno-rtti` | Position-independent codegen and RTTI descriptor toggles |
| `--time-passes`, `--print-passes`, `--inst-stats` | Log per-pass timings (`[Time]`), execution trace (`[Pass]`), and final instruction mix (`[InstStats]`) |
| `--dump-pipeline-json <path>` | Write complete pass-by-pass IR/CFG/liveness/frame/ASM JSON snapshot for `web/` Explorer |
| `--diag-level <error\|warning\|trace\|debug>`, `--diag-out <path>` | Diagnostic verbosity threshold and optional diagnostic output file |
| `-v`, `--verbose`, `-V`, `--version`, `-h`, `--help` | Verbose driver logging, version (`1.0.0`), and CLI help |

---

## Sub-Components

1. **In-Process EDG Frontend (`include/CFrontend/`, `src/CFrontend/`):**
   - `EdgWrapper` runs `edg_frontend` in-process behind a static mutex (`--c11 --gcc` for C; `--c++20 --g++` for experimental C++20), wiring `EzMusl` (`include/musl-compat` ahead of `include/musl`) or `include/freestanding`.
   - `EdgTypeMapper`, `EdgFrontendAdapter`, and `EdgFunctionLowerer` translate live EDG IL types, static initializers (including sparse `ck_init_repeat` and local constant address patches), `<8B` scalarized struct returns, `>8B` hidden `__sret` returns, GNU statement expressions, and `DALLOC` VLAs/`__builtin_alloca` into `EzMir` + `MirDebugMetadata`. Statement sequence numbers map to byte offsets in $O(1)$ via a TU-scoped `a_source_file*` cache and `SourceManager::getLineByNumber` (covered by `EdgFrontendTest.LargeTranslationUnitStatementLineMappingIsLinearTime`).
   - At `-O0 -g`, skipping `MirMem2RegPass` preserves static `StackFrameObject` slots so `EdgFrontendAdapter` binds local C variables to concrete frame displacements for `gdb` and WinDbg/CodeView.
2. **`ProtectorRuntimeBuilder` (`src/ProtectorRuntimeBuilder.cpp`):**
   - Active whenever `--ezprot-profile` or `--ezprot_debug` is passed (with default object output mode). Emits the protected user unit to a temp `.o`, compiles the 5 staged runtime C units (`EzProtectorRuntime.c`, `EzProtEnvAttest.c`, `EzProtGuardNetwork.c`, `EzProtTamperResponse.c`, `EzProtTelemetry.c`) in-process under the same protection profile, appends `EzProtectorPlatformSupport`, and invokes `ez-ld` to produce a linked executable.
3. **`PipelineTelemetry` & `EmissionEngine`:**
   - `PipelineTelemetry` implements `DiagnosticListener` and captures MIR dumps, CFG predecessors/successors, `DenseBitSet` liveness tables, frame layouts, and assembly listings into JSON.
   - `EmissionEngine` lowers globals/functions into `CodeEmitterContext`, resolves intra-section branch displacements, invokes `Dwarf5Emitter`/`CodeViewEmitter` and `Elf64Writer`/`CoffWriter`, and writes outputs atomically via `.tmp` rename.

---

## Tests

- `tests/EzCompilerTestSuite` (9 unit suites)
- `tests/EzCompilerEndToEndTests` (61 E2E compilation & execution tests)
- `tests/YarpgenDifferentialTests` (5 differential suites vs GCC)
- `tests/SqliteTestHarness` (2 full 250k+ LOC `sqlite3.c` amalgamation targets)

```bash
ctest --test-dir build -R "^T_(CFrontend|CommandLine|DebugInfoEmission|EdgFrontend|EndToEndCompilation|OptimizationPipeline|TargetResolver|VerificationPipeline)|EzCompilerEndToEnd" --output-on-failure
```
