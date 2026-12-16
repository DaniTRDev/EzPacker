# EzPacker Tests & Benchmarks

**Version:** `1.0.0-rc.1` | **Status:** **169 / 169 CTest targets PASS (100%)** | **Target Abstraction Lint:** **0 violations**

## Running Tests
> **Windows (MSYS2 UCRT64) note:** Prepend `C:\msys64\ucrt64\bin` and `<build>\bin` to `PATH` before running `cmake --build` or `ctest` so UCRT64 runtime DLLs resolve cleanly.

```powershell
# PowerShell (Windows)
$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"
ctest --test-dir build --output-on-failure --timeout 120 -j 8
```

```bash
# Linux
ctest --test-dir build --output-on-failure --timeout 120 -j $(nproc)
```

Architectural boundary lint (must stay 0 violations):
```bash
cmake -P cmake/CheckTargetAbstractionLint.cmake
```

---

## Test Suites Breakdown (169 CTest Targets)

| Suite | Count | What it verifies |
| :--- | ---: | :--- |
| `EzCore` (built-in) | 7 | `DiagnosticLogger`, `IntrusiveLinkedList`, `DenseBitSet`, `SourceManager`, `FlexNumber`, `DebugInfo`, `Concurrency`. |
| `EzMirTestSuite` | 20 | IR model, `.mir` parser, CFG/liveness/alias analyses, SSA (`NonSsaToSsa`, `Mem2Reg`), GVN, LICM, Peephole, Inliner, Verifier, Exceptions, `IMirTargetTransformInfo` regression (`T_MirTargetAbstractionRegression`). |
| `EzDslLexerTestSuite` | 8 | Lexing & parsing for `.tyf`, `.irdf`, `.tdf`, `.tidf`, `.isdf`, `.lad`, `.lrd`, `.ccdf`. |
| `EzDslSemaTestSuite` | 6 | Semantic validation across DSL dialects and target instruction tables. |
| `EzDslCodeGeneratorsTestSuite` | 12 | C++ generator outputs (type tables, MIR/target instructions, encoders, ISel, legalizer, calling conv, `TargetDesc`). Temp dirs isolated by PID for safe `-j` parallel runs. |
| `EzDslCliTestSuite` | 5 | `EzDslCli` option parsing, driver execution, legalize rules, MIR integration, info dumper. |
| `EzTripleTestSuite` | 13 | Legalizer, ABI lowerer, ISel, register coalescer, linear-scan register allocator, target peephole, frame lowerer, libcall registry, x86_64 & riscv64 descriptors/relocations. |
| `EzCodeEmitterTestSuite` | 8 | x86_64 & riscv64 instruction encoding/emission, branch relaxation, ELF64 & PE/COFF writers, DWARF5 & CodeView emitters, sanitizer stress tests. |
| `EzCompilerTestSuite` | 9 | `ezc` CLI parser, target resolver, EDG frontend regressions (C11 GNU statement exprs, `sret` struct returns, sparse `ck_init_repeat`, `__builtin_alloca`, plus C++20 POD/namespace/refs smoke tests), DWARF5/CodeView telemetry, opt/verify pipelines. |
| `EzCompilerEndToEndTests` | 61 | Live compiled & executed binaries: 12 Yarp freestanding (Win64 + SysV), 8 x86_64 ELF validations, 6 RISC-V 64 ELF validations (+ optional `qemu-riscv64` live execution on Linux/CI), 4 MIR backend (exceptions + SIMD), 21 Hosted C11 + `EzMusl` tests, 4 `EzProtector` profile matrix tests (`none`/`light`/`balanced`/`maximum`), 4 real-debugger `-g` smoke tests (`Dwarf5_X86_64`, `Dwarf5_RiscV64`, `CodeView_Win64`, `Gdb`), 3 negative tests. |
| `EzLinkerTestSuite` | 3 | System linker detection, `ez-ld` driver, SjLj exception runtime. |
| `EzProtectorTestSuite` | 10 | Core protection, MBA/CFF/SVP obfuscation, VM bytecode engine, tiered VM + CIA, integrity checks, platform backends, memory/anti-hook hardening. |
| `YarpgenDifferentialTests` | 5 | Bulk corpus (10 files), monolithic stress (`mega_stress.c`, ~3,623 LOC), and 6 curated regression seeds differentially checked against GCC. |
| `SqliteTestHarness` | 2 | Full 250k+ LOC SQLite 3.54 amalgamation (`sqlite3.c`): `SqliteAmalgamation_EzCompiler` (compile + `-j1` vs `-j4` bit-for-bit determinism + 10k runtime iterations, ~44 s) and `SqliteAmalgamation_EzProtector` (`--ezprot-profile light -O2` + runtime verification, ~37 s). |

---

## Benchmark Results (`ezc` vs `gcc`)

Measured on Windows x86_64 (MSYS2 UCRT64 `gcc` reference), workload `tools/ezc_bench/bench_workload.c`, 3 hot compile runs / 5 hot exec runs, after `1.0.0-rc.1` optimizations (Wave 1 + `-O2` inliner & LICM tuning).

### Reproduce
```bash
python tools/ezc_bench/ezc_bench.py \
  --ezc-bin build/bin/ezc.exe \
  --compare --gcc-bin C:/msys64/ucrt64/bin/gcc.exe \
  --opts O0,O1,O2 --jobs 1,2,4,8 \
  --hot-compile-runs 3 --hot-exec-runs 5
```

### Compile Time, Link Time, Code Size & Hot Runtime

| Config | ME+BE Compile | Link | Cold Run | Hot Run | `.text` (obj) | Instrs | Status |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| `ezc -O0 -j1` | 14.7 ms | 78.4 ms | 97.27 ms | 18.96 ms | 3.03 KB | 812 | PASS |
| `ezc -O0 -j4` | 14.8 ms | 76.2 ms | 97.49 ms | 19.14 ms | 3.03 KB | 812 | PASS |
| `gcc -O0` | 10.0 ms | 81.2 ms | 39.17 ms | 17.93 ms | 1.70 KB | 450 | PASS |
| `ezc -O1 -j1` | **25.3 ms** | **77.2 ms** | 114.40 ms | 13.33 ms | 1.18 KB | 314 | PASS |
| `ezc -O1 -j4` | **25.2 ms** | **75.5 ms** | 114.74 ms | 13.34 ms | 1.18 KB | 314 | PASS |
| `gcc -O1` | 30.0 ms | 88.0 ms | 32.31 ms | 11.19 ms | 0.97 KB | 244 | PASS |
| `ezc -O2 -j1` | **38.0 ms** | **74.4 ms** | 104.86 ms | **12.75 ms** | **1.39 KB** | **372** | PASS |
| `ezc -O2 -j4` | **38.4 ms** | **75.8 ms** | 104.94 ms | 13.28 ms | **1.39 KB** | **372** | PASS |
| `gcc -O2` | 50.0 ms | 81.5 ms | 31.92 ms | 10.54 ms | — | 362 | PASS |

### Real-World Amalgamation (`sqlite3.c`, 250k+ LOC)
- **`SqliteAmalgamation_EzCompiler`**: Compiles `sqlite3.c`, links, passes 10,000 SQLite queries, and verifies **bit-for-bit identical COFF output** across `-j1` and `-j4` (~44 s total).
- **`SqliteAmalgamation_EzProtector`**: Compiles `sqlite3.c` + `EzProtectorRuntime.c` at `-O2 --ezprot-profile light`, links, and passes 10,000 SQLite queries (~37 s total).

### Key Takeaways
- **Compile speed (ME+BE):** `ezc` is **15.7% faster than GCC at `-O1`** (25.3 ms vs 30.0 ms) and **24.0% faster than GCC at `-O2`** (38.0 ms vs 50.0 ms); `ez-ld` links ~9% faster than GCC's linker.
- **Runtime:** `ezc -O2` hot run is **12.75 ms vs GCC's 10.54 ms (1.21x)**, faster than `ezc -O1` (13.33 ms) and down from 16.35 ms pre-Wave-1.
- **Determinism:** Bit-for-bit identical `.text` size and instruction counts across `-j1`, `-j2`, `-j4`, and `-j8`.
