# EzPacker Verification & Benchmark Results (`tests/`)

**Version:** `1.0.0-rc.1` | **Total Registered CTest Targets:** `169` (with SQLite tarball) | **Target Abstraction Lint:** `0 violations`

| Environment | Result | Coverage Highlights |
| :--- | :---: | :--- |
| **Linux CI (`ubuntu-24.04`)** | **165 / 165 PASS** (~4.4 s) | All unit suites + 6 live `qemu-riscv64` executions + live `gdb` DWARF5 breakpoint/locals inspection + 20 `EzMusl` hosted tests + 4-profile `EzProtector` matrix + YARPGen differential tests. |
| **Windows CI (`windows-latest`, MSYS2 UCRT64)** | **167 / 167 PASS** (~17.7 s) | All unit suites + Win64 & SysV codegen + COFF CodeView CV8 + `EzMusl` Win32 `kernel32.dll` shims + 4-profile `EzProtector` matrix + YARPGen differential tests. |
| **Local Full Suite (+ SQLite 3.54 tarball)** | **169 / 169 PASS** | Adds `SqliteAmalgamation_EzCompiler` (`-O0/-O1/-O2`, `-j1` vs `-j4` SHA-256 determinism, 10k SQL queries) and `SqliteAmalgamation_EzProtector` (`--ezprot-profile light -O2` + 10k queries). |

---

## Running Verification Locally

```powershell
# Windows (PowerShell + MSYS2 UCRT64)
$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"
ctest --test-dir build --output-on-failure --timeout 180 -j 8
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

```bash
# Linux
ctest --test-dir build --output-on-failure --timeout 180 -j $(nproc)
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

### Targeted CTest Label Filters
```bash
ctest --test-dir build -L RiscV64     --output-on-failure   # RISC-V 64 ELF + QEMU E2E
ctest --test-dir build -L Qemu        --output-on-failure   # Live qemu-riscv64 execution (Linux)
ctest --test-dir build -L DebugInfo   --output-on-failure   # DWARF5, CodeView CV8, and live GDB smoke
ctest --test-dir build -L EzProtector --output-on-failure   # 4-profile EzProtector E2E matrix
ctest --test-dir build -L Musl        --output-on-failure   # 20 hosted C11/POSIX EzMusl runtime tests
ctest --test-dir build -L Yarpgen     --output-on-failure   # YARPGen differential testing vs GCC
```

---

## Suite-by-Suite Breakdown (169 Targets across 14 Suites)

| Suite Directory | Targets | What It Verifies |
| :--- | ---: | :--- |
| `EzCore/tests` | 7 | `DiagnosticLogger`, `IntrusiveLinkedList`, `DenseBitSet`, `SourceManager`, `FlexNumber`, `DebugInfo`, `Concurrency`. |
| `tests/EzMirTestSuite` | 20 | Core IR, `.mir` parser, CFG/dominators, liveness, alias analysis, `Mem2Reg`, `NonSsaToSsa`, GVN, LICM, Peephole, Inliner, Verifier, Exceptions, `T_MirTargetAbstractionRegression`. |
| `tests/EzDslLexerTestSuite` | 8 | Lexy parsing across `.tyf`, `.irdf`, `.tdesc`, `.idf`, `.isf`, `.lad`, `.lrd`, `.ezcc`. |
| `tests/EzDslSemaTestSuite` | 6 | Scoped symbol resolution and semantic validation across DSL dialects. |
| `tests/EzDslCodeGeneratorsTestSuite` | 12 | Generated C++20 output across all 10 `EzDsl` generators + `CppSourceEmitter`. |
| `tests/EzDslCliTestSuite` | 5 | `EzDslCli` argument parsing, driver execution (PID-isolated temp dirs), legalize rules, MIR integration, `InfoDumper`. |
| `tests/EzTripleTestSuite` | 13 | Legalizer, `TargetLibcallRegistry`, ABI lowerer, ISel, LinearScan & GraphColoring RA + coalescing, TargetPeephole, FrameLowerer, `X86_64` & `RiscV64` descriptors/relocations. |
| `tests/EzCodeEmitterTestSuite` | 8 | `X86_64` & `RiscV64` instruction encoders and code emitters, branch relaxation, `Elf64Writer` (`EF_RISCV_FLOAT_ABI_DOUBLE`) & `CoffWriter`, `Dwarf5Emitter` & `CodeViewEmitter`, stress tests. |
| `tests/EzCompilerTestSuite` | 9 | `ezc` CLI parser, `TargetResolver`, EDG C11 & experimental C++20 lowering regressions, debug info telemetry, optimization/verification pipelines. |
| `tests/EzCompilerEndToEndTests` | 61 | Freestanding YARP Win64/SysV binaries, `x86_64` & `riscv64` ELF structural validators (+ 6 live `qemu-riscv64` runs on Linux), MIR SIMD (`+avx2`) & exception tests, 20 hosted `EzMusl` runtime tests + 3 negative tests, 4-profile `EzProtector` matrix, and Python DWARF5/CodeView/GDB debugger verification. |
| `tests/EzLinkerTestSuite` | 3 | `SystemLinkerDetector`, `EzLinkerDriver`, and `EzExceptionRuntime` SjLj unwinding. |
| `tests/EzProtectorTestSuite` | 10 | Policy/schedule engine, linear & non-linear MBA, CFF/SVP/opaque obfuscation, `VmBytecodeEngine`, tiered `Fast`/`Ultra` VM, integrity guards, Win32/Linux backends, memory/anti-hook hardening. |
| `tests/YarpgenDifferentialTests` | 5 | 10-program `bulk_corpus`, single-TU `mega_stress.c` (~3,623 LOC), and curated `regression_seeds.txt` differentially executed against GCC. |
| `tests/SqliteTestHarness` | 2 | Full 250k+ LOC SQLite 3.54 (`sqlite3.c`, auto-enabled when `build/sqlite/sqlite-amalgamation-*` or `SQLITE_AMALGAMATION_DIR` is present): SHA-256 `-j1` vs `-j4` determinism, `--ezprot-profile light`, and 10,000 SQL operations vs GCC/Clang. |

---

## Benchmark Matrix (`ezc` vs `gcc`, Windows x86_64)

Workload: `tools/ezc_bench/bench_workload.c` (`int_mix` + 16,384-elem `shell_sort` + 128×128 FP64 `matmul` + 200k `sieve`), MSYS2 UCRT64 `gcc` reference, 3 hot compile runs / 5 hot execution runs:

| Configuration | ME+BE Compile | Link | Cold Run | Hot Run | `.text` (obj) | Instructions | Status |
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
