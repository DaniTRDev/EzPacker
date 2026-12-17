# EzCompiler

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzCompilerLib` (shared), `ezc` (CLI executable)

`EzCompiler` is the `ezc` compiler driver: it parses CLI flags, runs the in-process EDG C/C++ frontend (or `.mir` parser), orchestrates the parallel `-j N` middle-end/backend pipeline, dumps telemetry/IR, and drives `EzCodeEmitter` + `ez-ld`.

---

## The Approach: Deterministic Parallel Compilation (`-j N`)

Compiling a 250k+ LOC file like `sqlite3.c` on one core is slow, but naive multi-threading ruins reproducibility (random symbol numbering, scrambled section order, heap lock contention).

`CompilationPipeline` solves both cleanly:
1. Run module-level passes once (`MirInlinerPass` + optional `EzProtector`).
2. Sort functions by instruction count (**Longest Processing Time first**) so giant functions start immediately instead of trailing at the end.
3. Dispatch functions onto `EzCore::ThreadPool`. Each worker owns a **1 MB PMR scratch arena** and runs the full ME+BE pipeline on its function with zero shared locks.
4. Collect finished functions back in **original declaration order** before emitting `.o`/`.obj`. Result: `-j1`, `-j2`, `-j4`, and `-j8` produce **bit-for-bit identical** object files.

```mermaid
flowchart TD
    Src[".c / .cpp / .mir"] --> FE["FrontendAdapter (EDG in-process or MirParser)"]
    FE --> Mod["Module Passes: MirInlinerPass + Optional EzProtector"]
    Mod --> Sort["LPT Sort (largest functions first)"]
    Sort --> W1["Worker 1 (1MB PMR arena): ME -> BE"]
    Sort --> W2["Worker 2 (1MB PMR arena): ME -> BE"]
    Sort --> WN["Worker N (1MB PMR arena): ME -> BE"]
    W1 --> Join["Reassemble in deterministic declaration order"]
    W2 --> Join
    WN --> Join
    Join --> Emit["EmissionEngine -> Elf64Writer / CoffWriter (+ DWARF5 / CodeView)"]
    Emit --> Out[".o / .obj"]
```

---

## `ezc` CLI Reference

| Flag | What it does |
| :--- | :--- |
| `<input>` | Input `.c`, `.cpp`, or `.mir` file |
| `-o`, `--output <path>` | Output `.o` / `.obj` path |
| `--target <triple>` | Target triple (e.g. `x86_64-pc-windows-msvc`, `x86_64-unknown-linux-gnu`, `riscv64-unknown-linux-gnu`) |
| `-O0`, `-O1`, `-O2`, `-Os` | Optimization level (`-O0` skips ME opts for debuggability; `-O2` enables LoopRotate, LICM, IVSR, wider inlining) |
| `-j`, `--jobs <N>` | Parallel worker threads for per-function ME+BE (bit-for-bit deterministic) |
| `-fhosted` / `-ffreestanding` / `-nostdlib` | Switch between bundled `EzMusl` hosted headers vs `include/freestanding/` |
| `-I <dir>`, `-D <macro>` | Extra include directories and preprocessor defines |
| `-g`, `-g0`, `-g1`, `-g2` | Emit debug info (`-g`/`-g2` full locals + lines, `-g1` line tables only) |
| `--debug-format <dwarf\|codeview>` | Override default debug format (default: DWARF5 on ELF, CodeView CV8 on COFF) |
| `--emit-mir`, `--emit-legalized-mir`, `--emit-lowered-mir` | Dump MIR at frontend, post-legalizer, or post-lowering stage |
| `--ezprot-profile <none\|light\|balanced\|maximum>` | Enable `EzProtector` obfuscation/VM pipeline |
| `--time-passes`, `--print-passes`, `--inst-stats` | Print per-pass wall-clock timings, IR dumps, and instruction counts |
| `--dump-pipeline-json <file>` | Export full pass-by-pass JSON trace for the `web/` Explorer Workbench |
| `-fPIC`, `--rtti` / `--no-rtti`, `-mattr` / `--target-feature` | Codegen & subtarget feature toggles |
| `-V`, `--version` | Print `EZPACKER_VERSION_STRING` (`1.0.0-rc.1`) |

---

## Sub-Components & Subtle Details

### 1. In-Process EDG C/C++ Frontend (`CFrontend/`)
- **1.0 Scope:** Production **ISO C11** (verified on `sqlite3.c`, YARPGen, and 20 `EzMusl` hosted suites). **C++20 is experimental** in `1.0` (`--c++20 --g++`, POD classes, namespaces, `constexpr`, references, default args, `extern "C"`; full mangling/vtables/RAII/C++ exceptions are planned for `1.1.0`).
- **`EdgWrapper`**: Invokes `edg_frontend` in-process, wires freestanding or `EzMusl` (`compat_include/` + `staged_include/`) paths, and defines target ABI macros.
- **`EdgTypeMapper`**: Maps EDG IL scalars, padded structs/unions, bitfields, arrays, function pointers, and vectors into `MirTypeTable` + `DebugType`.
- **`EdgFrontendAdapter` & `EdgFunctionLowerer`**: Lowers globals (including sparse `ck_init_repeat` and `patchLocalConstantAddresses`), GNU statement expressions (`enk_statement`), VLAs/`__builtin_alloca` (`DALLOC`), short-circuit `&&`/`||`/`!` (`i32`), small-struct (`<= 8` B) value returns, and large-struct (`> 8` B) hidden `__sret` returns.
- **How `-O0 -g` local debugging works:**
  1. `EdgFunctionLowerer::createReference` maps EDG's real source line (`source_file_for_seq`) to a byte offset in `SourceManager` (calling `loadFile()` if the file isn't cached yet) so `.debug_line` entries point to the exact line.
  2. At `-O0 -g`, local variables are bound directly to static `StackFrameObject` slots via `MOV_ADDR`, and `EdgFrontendAdapter` iterates `lowerer.getLocals()` to emit `varBindings` with concrete frame offsets — so `gdb` can break on a line and print local variables cleanly.

### 2. Driver, Telemetry & Emission (`CommandLineOptions`, `TargetResolver`, `PipelineTelemetry`, `ProtectorRuntimeBuilder`, `EmissionEngine`)
- `TargetResolver`: Resolves `TargetTriple` + `-mattr` features to the registered `EzTargets` backend.
- `PipelineTelemetry`: Captures microsecond pass timings (`--time-passes`) and JSON snapshots (`--dump-pipeline-json`).
- `EmissionEngine`: Feeds lowered functions/globals + `MirDebugMetadata` into `EzCodeEmitter`. **Note:** only applies the x86 `-4` ELF PC-relative addend when `e_machine == EM_X86_64`.

---

## Everyday Examples
```bash
# Hosted C11 at -O2 with 4 parallel workers
ezc --hosted -O2 -j 4 app.c -o app.obj

# Cross-compile C11 to RISC-V 64 ELF with DWARF v5 debug info
ezc -ffreestanding -O0 -g --target riscv64-unknown-linux-gnu kernel.c -o kernel.o

# Inspect pass timings + export JSON for the web workbench
ezc -O2 --time-passes --dump-pipeline-json trace.json app.c -o app.obj
```

## Tests
- `tests/EzCompilerTestSuite` (9): `T_CFrontendAdapter`, `T_CFrontendEndToEnd`, `T_CommandLineParser`, `T_DebugInfoEmission`, `T_EdgFrontend`, `T_EndToEndCompilation`, `T_OptimizationPipeline`, `T_TargetResolver`, `T_VerificationPipeline`.
- `tests/EzCompilerEndToEndTests` (61), `tests/YarpgenDifferentialTests` (5), `tests/SqliteTestHarness` (2).

```bash
ctest --test-dir build -R "^T_(CFrontend|Compiler|DebugInfoEmission|EdgFrontend)|EzCompilerEndToEnd|EzCompilerYarpgen|SqliteAmalgamation" --output-on-failure
```
