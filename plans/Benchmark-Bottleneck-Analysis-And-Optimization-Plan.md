# Benchmark Bottleneck Analysis & Optimization Plan (No EzProt)

## 1. Benchmark Baseline

Command run:
```powershell
python tools\ezc_bench\ezc_bench.py --opts O0,O1,O2 --protect-profiles none --compare --hot-compile-runs 3 --hot-exec-runs 5
```

- **Target:** `tools/ezc_bench/bench_workload.c` (Windows x64)
- **Compiler:** `build/bin/ezc.exe` (`-j1`, `--hosted`, linked via `ez-ld`)
- **Reference Compiler:** `gcc` (`C:\msys64\ucrt64\bin\gcc.EXE`); `clang` not installed (omitted)

| Config | Cold Comp | Hot Comp | Longest Pass | Cold Run | Hot Run | Size | Status |
| :--- | ---: | ---: | :--- | ---: | ---: | ---: | :---: |
| `ezc -O0 -j1` | 2245.1ms | 95.3ms | `NonSsaToSsaPass` (8.02ms) | 151.39ms | 6.91ms | 242,176B | PASS |
| `ezc -O1 -j1` | 98.9ms | 99.6ms | `MirRegisterAllocatorPass` (7.71ms) | 123.56ms | 6.51ms | 241,664B | PASS |
| `ezc -O2 -j1` | 94.9ms | 97.4ms | `MirRegisterAllocatorPass` (7.67ms) | 111.84ms | 6.86ms | 241,664B | PASS |
| `gcc -O0` | 1681.9ms | 201.2ms | `-` | 61.59ms | 8.90ms | 141,074B | PASS |
| `gcc -O1` | 238.2ms | 229.8ms | `-` | 62.88ms | 7.04ms | 140,321B | PASS |
| `gcc -O2` | 278.8ms | 255.2ms | `-` | 60.23ms | 7.86ms | 141,044B | PASS |

### Top 5 Slowest Passes (`ezc --time-passes`)

- **`ezc -O0 -j1`**: `NonSsaToSsaPass` = 8.02ms (6x), `MirRegisterAllocatorPass` = 7.09ms (6x), `MirInstructionSelectorPass` = 6.14ms (6x), `CodeFlowAnalysisPass` = 1.30ms (6x), `MirFrameLowererPass` = 0.69ms (6x)
- **`ezc -O1 -j1`**: `MirRegisterAllocatorPass` = 7.71ms (6x), `NonSsaToSsaPass` = 6.18ms (6x), `MirInstructionSelectorPass` = 4.72ms (6x), `MirGvnPass` = 2.52ms (6x), `MirCfgSimplifyPass` = 2.49ms (12x)
- **`ezc -O2 -j1`**: `MirRegisterAllocatorPass` = 7.67ms (6x), `NonSsaToSsaPass` = 6.38ms (6x), `MirGvnPass` = 4.81ms (12x), `MirInstructionSelectorPass` = 4.33ms (6x), `MirCfgSimplifyPass` = 2.56ms (12x)

---

## 2. Per-Case Bottleneck Root-Cause Analysis

### Case 1: `ezc -O0 -j1`
1. **`NonSsaToSsaPass` (8.02ms, 6x — #1 bottleneck):**
   - Runs unconditionally even at `-O0` (`EzCompiler/src/CompilationPipeline.cpp:815`).
   - Uses `std::pmr::unordered_map` / `std::pmr::unordered_set` for def-sites, block-local defs, and dominance frontiers instead of dense ID-indexed vectors (`EzMir/src/MirPasses/Passes/NonSsaToSsaPass.cpp`).
2. **`MirRegisterAllocatorPass` (7.09ms, 6x — #2 bottleneck):**
   - Uses `LinearScan` at `-O0`, yet takes nearly as long as `GraphColoring` at `-O1`/`-O2` (7.71ms / 7.67ms) due to per-function `RegisterAllocatorCtx` + strategy heap allocation, full `LivenessAnalysisPass` dependency, and repeated `passManager->invalidateAnalysis()` (`EzTriple/src/RegisterAllocator/MirRegisterAllocatorPass.cpp`).
3. **`MirInstructionSelectorPass` (6.14ms, 6x — #3 bottleneck):**
   - `splitCriticalPhiEdges()` scans all blocks and instructions and invalidates analyses before target instruction selection (`EzTriple/src/InstructionSelector/MirInstructionSelectorPass.cpp`).

### Case 2: `ezc -O1 -j1`
1. **`MirRegisterAllocatorPass` (7.71ms, 6x — #1 bottleneck):**
   - `GraphColoring` with coalescing, liveness analysis, and interference-graph construction.
2. **`NonSsaToSsaPass` (6.18ms, 6x) & `MirInstructionSelectorPass` (4.72ms, 6x):**
   - Same structural overhead as `-O0`.
3. **`MirGvnPass` (2.52ms, 6x) & `MirCfgSimplifyPass` (2.49ms, 12x):**
   - `MirGvnPass` allocates a `std::vector<OperandKey>` inside `ExprKey` for every pure candidate instruction (`EzMir/src/MirPasses/Passes/MirGvnPass.cpp:50-60`).
   - `CompilationPipeline.cpp:828,835` unconditionally calls `passManager.invalidateAnalysis()` even when a pass did not modify MIR, forcing `MirCfgSimplifyPass` and downstream passes to recompute CFG/dominator/liveness analyses.

### Case 3: `ezc -O2 -j1`
1. **`MirRegisterAllocatorPass` (7.67ms, 6x) & `NonSsaToSsaPass` (6.38ms, 6x):**
   - Same primary bottlenecks as `-O1`.
2. **`MirGvnPass` (4.81ms, 12x — 2x `-O1` cost):**
   - `CompilationPipeline.cpp:846` runs a second `MirGvnPass` post-LICM unconditionally, even when `MirLicmPass` made zero modifications, and `invalidateAnalysis()` forces full CFG/alias recomputation between them.

### Cross-Cutting Bottlenecks
- **Unaccounted Compile/Link Overhead (~70ms of 95–99ms hot compile):** All timed passes sum to ~23–28ms; the remaining ~70ms is frontend/MIRgen + `ezc`/`ez-ld` process spawn + linking.
- **Binary Size Bloat (241–242 KB vs GCC 140–141 KB):** ~100 KB overhead in `ez-ld` output (static runtime/section padding/unstripped symbols).
- **Benchmark Workload Resolution:** Hot runtimes (~6.5–8.9ms) are dominated by Windows process startup (~5–6ms), masking real `-O0`/`-O1`/`-O2` vs GCC runtime differences.

---

## 3. Detailed Phased Optimization Plan

### Phase 1: Quick Wins — Pipeline & Redundant Work

#### 1.1 Conditional Analysis Invalidation & Conditional Post-LICM GVN
- **Files:** `EzCompiler/src/CompilationPipeline.cpp` (lines 821–870)
- **Changes:**
  - Extend `runCheckedPass<PassT>(...)` to accept an optional `bool *outModified = nullptr` (or return `std::optional<MirPassResult>`) capturing `res.m_modifiedMir`.
  - Replace unconditional `passManager.invalidateAnalysis()` calls at lines 828, 835, 844, 851, 859, 866 with `if (modified) passManager.invalidateAnalysis();`.
  - At `-O2` (lines 837–852), capture `bool licmModified = false;` from `MirLicmPass` and only run the second `MirGvnPass` ("Post-LICM GVN") when `licmModified` is `true`.
- **Expected Impact:** Cuts `-O2` `MirGvnPass` time by ~40–50% on functions where LICM makes no changes, and eliminates redundant CFG/dominator/alias rebuilds across `-O1`/`-O2`.
- **Verification:** Rebuild `ezc`, run `ctest --test-dir build --output-on-failure`, and re-run `ezc_bench.py` confirming `MirGvnPass` invocation count drops from `12x` toward `6x` at `-O2` and all benchmarks `PASS`.

#### 1.2 Eliminate Per-Instruction Heap Allocations in `MirGvnPass`
- **Files:** `EzMir/src/MirPasses/Passes/MirGvnPass.cpp` (lines 50–78)
- **Changes:**
  - Replace `std::vector<OperandKey> ops;` inside `ExprKey` with a small-buffer layout: `std::array<OperandKey, 4> inlineOps{}; uint8_t count{ 0 }; std::vector<OperandKey> overflowOps;` so 99%+ of MIR instructions (1–3 operands) never heap-allocate during GVN hash lookup/insertion.
  - Update `ExprKey::operator==` and `ExprKeyHash::operator()` to hash/compare `inlineOps[0..count]` (and `overflowOps` only when `count > 4`).
- **Expected Impact:** Eliminates thousands of heap allocations per function in `MirGvnPass`, reducing `-O1`/`-O2` GVN time by ~30–50%.
- **Verification:** Rebuild `ezc`, run `MirGvnPass` unit tests, `SqliteAmalgamation_EzCompiler`, and `ezc_bench.py`.

---

### Phase 2: Top Pass Hotspots (`NonSsaToSsaPass` & `MirRegisterAllocatorPass`)

#### 2.1 Dense ID-Indexed Containers in `NonSsaToSsaPass`
- **Files:** `EzMir/include/MirPasses/Passes/NonSsaToSsaPass.h` (lines 10–47), `EzMir/src/MirPasses/Passes/NonSsaToSsaPass.cpp`
- **Changes:**
  - Replace `std::pmr::unordered_map<MirId, MirId> m_immDomTree`, `std::pmr::unordered_map<MirId, size_t> m_postOrderIndexes`, `std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>> m_defSites`, `std::pmr::unordered_set<MirId> m_nonLocalRegs`, and `std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>> m_domFrontier` with dense `std::pmr::vector` tables indexed by compact block index `[0..numBlocks)` and virtual-register index `[0..maxVregId]` (using flat bitsets or sorted small vectors for def-sites and dominance frontiers).
  - Reuse the `fnArena` monotonic buffer across functions via `fnArena.release()` instead of re-allocating stack/heap hash buckets on every function.
  - **Note:** Keep `NonSsaToSsaPass` enabled at `-O0` (`CompilationPipeline.cpp:815`).
- **Expected Impact:** Reduces `NonSsaToSsaPass` from ~6–8ms (6x) by 2–4x across all `-O` levels (and potentially removes it at `-O0` if downstream passes allow).
- **Verification:** Rebuild `ezc`, run `ctest -R "Ssa|SqliteAmalgamation"`, and re-run `ezc_bench.py`.

#### 2.2 Reduce Per-Function Allocation & Liveness Overhead in `MirRegisterAllocatorPass`
- **Files:** `EzTriple/include/RegisterAllocator/MirRegisterAllocatorPass.h`, `EzTriple/src/RegisterAllocator/MirRegisterAllocatorPass.cpp` (lines 55–82)
- **Changes:**
  - Cache and reuse the `IRegisterAllocationStrategy` instance on `MirRegisterAllocatorPass` (only recreate if `m_strategyKind` changes) instead of calling `createRegisterAllocationStrategy(m_strategyKind)` on every function.
  - Profile `LinearScan` vs `GraphColoring` inside `MirRegisterAllocatorPass::run()` to separate `LivenessAnalysisPass` time from actual allocation/rewrite time; if `LinearScan` at `-O0` is paying for full interference-graph/liveness structures it doesn't need, add a fast-path live-interval builder for `LinearScan`.
  - Avoid calling `passManager->invalidateAnalysis()` twice on failure or when downstream passes don't consume liveness.
- **Expected Impact:** Reduces `MirRegisterAllocatorPass` from ~7.1–7.7ms (6x), especially widening the `-O0` (`LinearScan`) speed advantage over `-O1`/`-O2` (`GraphColoring`).
- **Verification:** Rebuild `ezc`, run `ctest -R "RegAlloc|RegisterAllocator|SqliteAmalgamation"`, and re-run `ezc_bench.py`.

---

### Phase 3: Benchmark Fidelity, Compile/Link Split & Binary Size Audit

#### 3.1 Split Compile vs Link Timing in `tools/ezc_bench/ezc_bench.py`
- **Files:** `tools/ezc_bench/ezc_bench.py`
- **Changes:**
  - Record and display `ezc` compile time separately from `ez-ld` link time (e.g., `Hot Comp` = `ezc` + `ez-ld`, with a breakdown column or summary line) so the ~70ms non-pass overhead is attributed accurately between frontend/MIRgen, `ezc` startup, and `ez-ld` linking.

#### 3.2 Scale `tools/ezc_bench/bench_workload.c` for Real Runtime Differentiation
- **Files:** `tools/ezc_bench/bench_workload.c`, `tools/ezc_bench/ezc_bench.py`
- **Changes:**
  - Add a configurable `--scale` / `-DBENCH_SCALE=N` (defaulting to a scale that takes ~50–100ms hot runtime on `-O0`, e.g., `SORT_N=16384`, `MAT_N=128`, `SIEVE_N=200000`, `rounds=5000000`) and optionally print internal compute-only elapsed time alongside wall-clock process time.
  - This removes Windows process-spawn noise (~5–6ms) and exposes actual `-O0` vs `-O1` vs `-O2` vs `gcc` codegen performance.

#### 3.3 Audit `ez-ld` Binary Size Overhead (~100 KB Delta vs GCC)
- **Changes:**
  - Inspect PE sections (`objdump -h` / `llvm-objdump -h` / `dumpbin /headers`) of `ezc` vs `gcc` executables to identify whether the ~100 KB delta (241 KB vs 141 KB) comes from static runtime objects, unstripped debug/symbol tables, or section alignment padding, and log targeted size-reduction follow-ups.
- **Verification:** Re-run `ezc_bench.py` with scaled workload and confirm clear runtime separation between `-O0`, `-O1`, `-O2`, and `gcc`, plus compile-vs-link breakdown.

---

## 4. Verification Criteria
- Re-run `ezc_bench.py --opts O0,O1,O2 --protect-profiles none --compare --hot-compile-runs 3 --hot-exec-runs 5` after each phase.
- Target measurable reductions in `MirGvnPass` (`-O2`), `NonSsaToSsaPass`, `MirRegisterAllocatorPass`, and total hot compile time, with all `PASS` statuses and `ctest` green.
