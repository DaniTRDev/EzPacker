# Compiler Stage Performance Benchmarks & Evaluation

[EzPacker Documentation Index](index.md) > **Compiler Stage Performance Benchmarks**

This document tracks the end-to-end compilation throughput, memory footprint (peak RSS), per-stage / per-pass timing breakdown, empirical scaling behavior, and comparisons against local GCC and public compiler baselines for `ezc` (Release build, `cmake-build-release/bin/ezc`).

---

## 1. Benchmark Methodology

- **Build configuration**: `CMAKE_BUILD_TYPE=Release` (`gcc 13.3.0`, x86-64 Linux host, 2 vCPUs).
- **Sampling protocol**: 1–2 warmup invocations followed by 2–5 timed iterations; reporting **median** and **p95** wall-clock time (ms), throughput (**KLOC/s**), peak **RSS** (KB via `getrusage`), and emitted `.text` section size (`size`).
- **Instrumentation isolation**: Clean `-o` invocations are measured separately from `--time-passes` runs (`< 1%` instrumentation overhead confirmed on `examples/mega_stress.c`).
- **Targets**: `x86_64-linux-gnu` (C + MIR) and `riscv64-unknown-linux-gnu` (MIR).

---

### Run the object compilation benchmark

From the repository root, supply an input known to compile with the selected target and driver:

```sh
python tools/ezc_bench.py input.c --ezc build/bin/ezc --target x86_64-linux-gnu --opt O2 --jobs 1 --warmups 1 --runs 5
```

Each iteration starts a fresh compiler process and emits an object in a temporary directory. The JSON report includes measured wall times (excluding warmups), their median and nearest-rank p95, physical source lines per median millisecond (KLOC/s), and the last object's total size in bytes. Historical peak RSS, section sizes and per-pass figures below use separate instrumentation. The MCP tool uses the same sampling code. [Agent setup](ezc_mcp.md)

## 2. Baseline: `ezc` vs Local `gcc 13.3.0` (Pre-Optimization)

| Input (LOC) | Compiler | Opt | Target | Median (ms) | p95 (ms) | KLOC/s | Peak RSS (KB) | `.text` (B) |
|---|---|---:|---|---:|---:|---:|---:|---:|
| `examples/mega_stress.c` (3,623) | `ezc` (`-o`) | `-O0` | `x86_64-linux-gnu` | 1,152.23 | 1,161.49 | 3.14 | 319,836 | 31,827 |
| `examples/mega_stress.c` (3,623) | `ezc` (`-o`) | `-O2` | `x86_64-linux-gnu` | 1,321.08 | 1,383.78 | 2.74 | 331,744 | 27,963 |
| `examples/mega_stress.c` (3,623) | `gcc` (`-ffreestanding -c`) | `-O0` | `x86_64-linux-gnu` | 115.80 | 117.44 | 31.29 | 28,220 | 19,698 |
| `examples/mega_stress.c` (3,623) | `gcc` (`-ffreestanding -c`) | `-O1` | `x86_64-linux-gnu` | 218.79 | 220.06 | 16.56 | 30,648 | 8,606 |
| `examples/mega_stress.c` (3,623) | `gcc` (`-ffreestanding -c`) | `-O2` | `x86_64-linux-gnu` | 307.75 | 313.05 | 11.77 | 33,380 | 9,863 |
| `examples/09_freestanding_kernel.c` (82) | `ezc` | `-O0` | `x86_64-linux-gnu` | 8.61 | 15.67 | 9.53 | 10,324 | 1,046 |
| `examples/09_freestanding_kernel.c` (82) | `ezc` | `-O2` | `x86_64-linux-gnu` | 9.14 | 9.21 | 8.97 | 10,484 | 931 |
| `examples/09_freestanding_kernel.c` (82) | `gcc` | `-O0` | `x86_64-linux-gnu` | 21.42 | 21.47 | 3.83 | 20,868 | 696 |
| `examples/09_freestanding_kernel.c` (82) | `gcc` | `-O2` | `x86_64-linux-gnu` | 30.51 | 30.63 | 2.69 | 22,864 | 483 |
| `examples/branch_control_flow.mir` (66) | `ezc` | `-O2` | `x86_64` / `riscv64` | 9.67 / 9.55 | 9.78 / 10.07 | 6.83 / 6.91 | 9,564 / 9,564 | 260 / 172 |
| `examples/exception_handling.mir` (68) | `ezc` | `-O2` | `x86_64` / `riscv64` | 10.27 / 18.04 | 10.62 / 19.23 | 6.62 / 3.77 | 9,516 / 9,516 | 259 / 244 |
| `examples/vector_simd_avx.mir` (43) | `ezc` | `-O2` | `riscv64-unknown-linux-gnu` | 10.71 | 10.92 | 4.02 | 9,472 | 180 |

---

## 3. Baseline Stage-Gate & Per-Pass Breakdown (`examples/mega_stress.c`, 148 Functions)

### Stage-Gate Wall Time & Peak RSS
| Stage Gate | `-O0` Median (ms) | `-O0` RSS (KB) | `-O2` Median (ms) | `-O2` RSS (KB) |
|---|---:|---:|---:|---:|
| `--emit-mir` (Frontend + Mid-End) | 127.29 | 43,076 | 185.89 | 52,996 |
| `--emit-legalized-mir` (+ Legalization) | 130.59 | 43,260 | 190.66 | 53,036 |
| `--emit-lowered-mir` (+ Target Lowering / RA) | 1,052.98 | 319,812 | 1,332.58 | 331,244 |
| `-S` (+ Assembly Text) | 1,050.87 | 319,088 | 1,299.83 | 330,940 |
| `-o` (+ `EmissionEngine` ELF64) | 1,068.69 | 319,884 | 1,307.91 | 331,748 |

### `--time-passes` Breakdown
| Pass | `-O0` Total (ms) | `-O0` % | `-O2` Total (ms) | `-O2` % | Calls (`-O0` / `-O2`) |
|---|---:|---:|---:|---:|---:|
| `MirRegisterAllocatorPass` | **851.62** | **85.8%** | **1,036.11** | **83.0%** | 148 / 148 |
| `CodeFlowAnalysisPass` | 95.43 | 9.6% | 96.02 | 7.7% | 148 / 148 |
| `LivenessAnalysisPass` | 6.60 | 0.7% | **74.04** | **5.9%** | 148 / 296 |
| `NonSsaToSsaPass` | 16.27 | 1.6% | 16.14 | 1.3% | 148 / 148 |
| `MirInstructionSelectorPass` | 11.35 | 1.1% | 11.50 | 0.9% | 148 / 148 |
| `MirFrameLowererPass` | 4.30 | 0.4% | 4.13 | 0.3% | 148 / 148 |
| `MirAbiLowererPass` | 3.00 | 0.3% | 3.23 | 0.3% | 148 / 148 |
| `MirTargetPeepholePass` | — | — | 2.59 | 0.2% | 0 / 148 |
| `MirLegalizerPass` | 2.27 | 0.2% | 2.32 | 0.2% | 148 / 148 |
| `MirVerifierPass` | 1.07 | 0.1% | 1.14 | 0.1% | 148 / 148 |
| `MirFunctionSignatureLegalizerPass` | 0.66 | 0.1% | 0.79 | 0.1% | 148 / 148 |
| `MirPeepholePass` | — | — | 0.76 | 0.1% | 0 / 148 |

---

## 4. Baseline Empirical Scaling & Public Compiler Comparison

### Synthetic Scaling Exponents (`-O2`)
- **Basic block count** (`synth_bb_N.c`, N ∈ {25, 50, 100, 150}, 0 spill iterations):
  - Wall time scales as **O(N^2.91)** (`17,283.53 ms` at N=150 at `-O2` vs `150.33 ms` at `-O0`).
  - `MirRegisterAllocatorPass` scales as **O(N^2.99)**; `LivenessAnalysisPass` scales as **O(N^1.65)**.
- **Virtual register / op count** (`synth_vreg_N.c`, N ∈ {25..200}, 2 spill iterations):
  - Wall time scales as **O(N^2.05)** (`13,908.45 ms` and **704 MB RSS** at N=200 at `-O2` vs `71.08 ms` and `23 MB` at `-O0`).

### Comparison vs Public Compilers
- **GCC 13.3.0 (`-ftime-report` on `mega_stress.c`)**: `integrated RA + LRA` consumes ~15–31% of total compile time (`33.4 MB` peak RSS at `-O2`, `11.77 KLOC/s`).
- **Clang / LLVM (`-ftime-report` at `-O2`)**: Typically allocates 30–50% to Frontend, 15–30% to IR Mid-End, and 20–40% to Backend (ISel 5–15%, RegAlloc 5–12% of total).
- **Lightweight compilers**: **TCC** reaches ~100–130+ KLOC/s (single-pass); **chibicc** standalone reaches ~7–15 KLOC/s. `ezc`'s frontend+midend (`--emit-mir`) already runs at ~19.5–28.5 KLOC/s, but `MirRegisterAllocatorPass` (83–86% of pass time) pulls end-to-end throughput down to **2.74 KLOC/s**.

---

## 5. Post-Optimization Results (Milestones 1–4)

Following the 4 optimization milestones (dense-indexed interference graph & linear-scan coalescing, split persistent/iteration-scoped PMR scratch arenas, per-function liveness recomputation, and lazy spill-cost evaluation):

### Before vs After: Real Corpus (`x86_64-linux-gnu` & `riscv64-unknown-linux-gnu`)
| Input (LOC) | Target | Opt | Before Med (ms) | After Med (ms) | Speedup | After KLOC/s | Before RSS (KB) | After RSS (KB) |
|---|---|---|---:|---:|---:|---:|---:|---:|
| `examples/mega_stress.c` (3,623) | `x86_64` | `-O0` | 1,065.54 | **873.28** | **1.22x** | 4.15 | 319,836 | **213,928** (-33.1%) |
| `examples/mega_stress.c` (3,623) | `x86_64` | `-O2` | 1,315.87 | **919.09** | **1.43x** | 3.94 | 331,744 | **221,012** (-33.4%) |
| `examples/09_freestanding_kernel.c` (82) | `x86_64` | `-O2` | 9.14 | **8.56** | 1.07x | 9.58 | 10,484 | 9,716 |
| `examples/c_kernel_queue.c` (107) | `x86_64` | `-O2` | 11.03 | **10.04** | 1.10x | 10.65 | 11,012 | 9,988 |
| `examples/branch_control_flow.mir` (66) | `riscv64` | `-O2` | 9.55 | **9.28** | 1.03x | 7.12 | 9,564 | 8,712 |
| `examples/exception_handling.mir` (68) | `riscv64` | `-O2` | 18.04 | **10.21** | **1.77x** | 6.66 | 9,516 | 9,064 |

On `examples/mega_stress.c -O2` (`--time-passes`), `MirRegisterAllocatorPass` total time dropped from `1,036.11 ms` to **`635.81 ms`** (**1.63x**), and max single-function RA time dropped from `73.28 ms` to **`6.36 ms`** (**11.5x**).

### Before vs After: Synthetic Scaling (`-O2`)
| Stress Workload | Before Wall (ms) | After Wall (ms) | Speedup | Before RSS (KB) | After RSS (KB) | Memory Reduction |
|---|---:|---:|---:|---:|---:|---:|
| `synth_vreg_200.c` (200 vars, 1 BB) | 13,908.45 | **36.15** | **384.7x** | 704,096 | **14,112** | **49.9x** |
| `synth_vreg_800.c` (800 vars, 1 BB) | *(infeasible)* | **188.12** | — | — | **35,060** | — |
| `synth_bb_150.c` (150 BBs) | 17,283.53 | **238.22** | **72.5x** | 160,464 | **109,404** | 1.47x |
| `synth_bb_600.c` (600 BBs) | *(>1,000s proj.)* | **4,045.33** | — | — | 1,510,540 | — |

- **Empirical `-O2` Scaling Exponents (α)**:
  - Virtual register pressure (`25..200`): **O(N^2.05) → O(N^0.72)** (near-linear up to 800 vars at α = 0.87).
  - Basic block count (`25..150`): **O(N^2.91) → O(N^1.54)**.

---

## 6. Stage Optimizations & Parallelization (`perf/compiler-parallel-and-stage-optimizations`)

Building on Milestones 1–4, the compiler backend was further optimized across four architectural pillars:
1. **Per-Function `MirPassManager` Scoping (`O(F^2) → O(F)`)**: `MirPassManager::setActiveFunction()`, `runOnFunction()`, and `getAnalysisForFunction()` scope analysis passes (`CodeFlowAnalysisPass`, `LivenessAnalysisPass`) to the active function instead of re-scanning all `F` module functions on every pass/function. Reclaimable `std::pmr::unsynchronized_pool_resource` pools prevent dead-node leaks across analysis resets.
2. **Fast `-O0` Linear-Scan Register Allocation**: `IRegisterAllocationStrategy` decouples allocation algorithms (`LinearScanStrategy` for `-O0`, `GraphColoringStrategy` for `-O1`/`-O2`/`-Os`).
3. **Per-Function Register Registry & Pre-Pass Rebinding**: `MirFunctionRegisterInfo` provides O(1) per-function virtual register lookup (`registerVReg` / `getRegister`), and `MirFunction::rebindWorkerArena()` / `allocateLocalId()` partition IDs and PMR allocations per worker.
4. **Deterministic Parallel Backend (`-j` / `--jobs`)**: `EzCore::Concurrency::ThreadPool` and `parallelFor` execute the per-function MIR optimization, legalization, instruction selection, register allocation, and frame lowering pipeline concurrently across functions using isolated per-worker arenas, target pass instances (`TargetDesc::create*()`), thread-local diagnostic buffers (`DiagnosticThreadBufferGuard`), and deterministic in-order telemetry/diagnostic merging (`FunctionTelemetryBuffer`, `PipelineTelemetry::mergeBuffer()`).

### Reproducible Methodology
- **Host**: 2 vCPUs, `CMAKE_BUILD_TYPE=Release` (`cmake-build-release/bin/ezc`).
- **Workload**: `tests/YarpgenDifferentialTests/mega_stress.c` (3,623 lines / 169,997 bytes / 148 functions).
- **Protocol**: 1 warmup run + 5 measured runs; `--time-passes` for per-pass timings; `/usr/bin/time -v` for Peak RSS.

### End-to-End Baseline vs After (`-j 1` and `-j 2`)

| Mode | Baseline (ms) | After `-j 1` (ms) | After `-j 2` (ms) | Speedup (`-j 2` vs Baseline) | Baseline Peak RSS (KB) | After `-j 1` RSS (KB) | After `-j 2` RSS (KB) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `-O0` | 977.39 | 105.71 | **85.19** | **11.47x** | 215,944 | 36,736 | 37,276 |
| `-O2` | 1,008.70 | 122.63 | **94.18** | **10.71x** | 223,028 | 37,020 | 37,728 |
| `-O2 -g` | 923.70 | 127.24 | **97.85** | **9.44x** | 224,088 | 38,012 | 38,764 |

### Key `-O2` Per-Pass Improvements (`--time-passes`)

| Pass | Baseline (ms) | After (ms) |
|---|---:|---:|
| `MirRegisterAllocatorPass` | 660.91 | **25.48** |
| `CodeFlowAnalysisPass` | 89.20 | **0.67** |
| `LivenessAnalysisPass` | 71.22 | **10.40** |
| `NonSsaToSsaPass` | 16.80 | **13.21** |
| `MirInstructionSelectorPass` | 11.50 | **10.10** |

---

## 7. Sparse Liveness, Scalable Interference Graph & Parallel Code Emission (Milestone 1)

Building on Section 6 (`perf/sparse-liveness-and-parallel-emission`), three additional backend/emission bottlenecks were eliminated:
1. **Sparse Bitset Liveness (`FunctionLivenessData` + Backward Worklist)**: `LivenessAnalysisPass` now stores per-function compact `DenseBitSet` vectors (`FunctionLivenessData`) partitioned into cross-block (`[0, m_numGlobalRegs)`) and block-local registers, solving backward dataflow via a postorder worklist instead of `std::pmr::unordered_set` allocations per block. `LivenessResult` exposes `forEachLiveIn`/`forEachLiveOut`/`isLiveIn`/`isLiveOut` and `materializeLegacySets()` for backward compatibility.
2. **Scalable Sparse Interference Graph (`> 1024` Nodes)**: `RegisterAllocatorCtx::ScratchState` switches from dense `m_adjBits` bit-matrices to packed 64-bit `m_sparseEdges` when node count exceeds `SparseGraphThreshold` (`1024`), preventing quadratic memory growth on large functions.
3. **Deterministic Parallel Per-Function Code Emission (`EmissionEngine`)**: `EmissionEngine` emits function machine code, relocations, and debug line/frame records into per-function isolated buffers concurrently across workers, then merges sections and resolves relocations deterministically in module order (`sha256sum`-identical between `-j 1` and `-j 2`).

### Measured Results (2 vCPUs, Release Build)

#### `mega_stress.c` (`3,623 lines / 169,997 bytes / 148 functions`)
| Mode | `-j 1` Wall | `-j 1` Peak RSS | `-j 2` Wall | `-j 2` Peak RSS | Determinism |
|---|---:|---:|---:|---:|---|
| `-O0` | `0.10s` | `36,112 KB` | `0.07s` | `36,264 KB` | Identical `sha256sum` |
| `-O2` | `0.11s` | `36,404 KB` | `0.09s` | `36,932 KB` | Identical `sha256sum` |
| `-O2 -g` | `0.12s` | `37,304 KB` | `0.09s` | `37,852 KB` | Identical `sha256sum` |

#### `synth_bb_600` (600 if/else diamonds + 24 loops)
| Mode | Wall Time | Max RSS |
|---|---:|---:|
| `-O0` | `0.29s` | `86,636 KB` |
| `-O2` | `0.50s` | `135,796 KB` |

*(Compare `-O2` on `synth_bb_600`: `4,045.33 ms` / `1,510,540 KB` RSS in Section 5 → **`0.50s` / `135,796 KB` RSS** — an ~8.1x wall-time speedup and ~11.1x RSS reduction.)*

---

## 8. Middle-End Optimization Pipeline: CFG Simplification, Alias Analysis, GVN & LICM (Milestone 2)

Building on Milestone 1 (`feat/middle-end-gvn-licm-cfg-aa`), the SSA middle-end optimization pipeline was expanded with:
1. **Dominator Tree & Natural Loop Detection (`CodeFlowAnalysisPass`)**: Lengauer-Tarjan dominator tree (`getIdom`, `dominates`, `getDomTreeChildren`), reverse post-order (`getReversePostOrder`), and innermost-first `NaturalLoop` hierarchy (`getLoops`, `getLoopDepth`).
2. **Fixed-Point CFG Simplification (`MirCfgSimplifyPass`)**: Constant/identical-target `BR_COND` folding, trivial `PHI` folding, unreachable block elimination, empty trampoline jump threading, and linear `A -> B` block merging.
3. **SSA Alias & Escape Analysis (`MirAliasAnalysisPass`)**: Address tracing (`StackObject`, `GlobalVar`, `AllocaReg`) and escape tracking across calls, stores, and returns (`getLocation`, `alias`, `getModRefInfo`, `isEscaped`).
4. **Global Value Numbering (`MirGvnPass`, `OPT-01`)**: Dominator-tree scoped GVN/CSE, constant folding, algebraic simplification, local load/store-to-load forwarding, and worklist SSA DCE.
5. **Loop-Invariant Code Motion (`MirLicmPass`, `OPT-02`, `-O2`)**: Innermost-first loop-invariant instruction and alias-safe header load hoisting into lazily reused/synthesized preheaders, followed by a second `MirGvnPass` pass.

### Measured Results (2 vCPUs, Release Build)

#### `mega_stress.c` (`3,623 lines / 169,997 bytes / 148 functions`)
| Mode | `.text` Size | `.text` Reduction vs `-O0` | Wall Time | Peak RSS |
|---|---:|---:|---:|---:|
| `-O0` | `34,252 B` | — | `0.10s` | `37,160 KB` |
| `-O1` | `21,479 B` | **-37.3%** | `0.11s` | `36,784 KB` |
| `-O2` | `21,479 B` | **-37.3%** | `0.11s` | `36,860 KB` |
| `-Os` | `21,479 B` | **-37.3%** | `0.11s` | `36,840 KB` |
| `-O2 -g` | `21,479 B` | **-37.3%** | `0.12s` | `37,596 KB` |

#### `synth_bb_600` (`-O2`, 600 if/else diamonds + 24 loops)
| Mode | Wall Time | Max RSS |
|---|---:|---:|
| `-O2` (Milestone 1) | `0.50s` | `135,796 KB` |
| `-O2` (Milestone 2, post-`MirCfgSimplifyPass`) | **`0.19s`** | **`37,604 KB`** |

---

## 9. Backend Register Allocation, Rematerialization & x86-64 SIB Addressing (Milestone 3)

Building on Milestone 2 (`feat/backend-ra-loop-remat-addressing`), the backend code generator and register allocator were upgraded with:
1. **Loop-Depth Weighted Spill Costs (`OPT-03`)**: `RegisterAllocatorCtx::m_cfg` supplies `CodeFlowResult` loop depths to `MirRegisterAllocator::calculateSpillCost()` and `LinearScanStrategy::allocate()`, weighting per-instruction defs/uses by `10^min(depth, 4)` so inner-loop values stay in physical registers.
2. **Cross-Block Rematerialization**: `MirRegisterAllocator` and `LinearScanStrategy` identify single-def (`defCount == 1`) rematerializable virtual registers with zero virtual register inputs (including target-selected constant/address definitions in `X86_64RegisterAllocator` and `RiscV64RegisterAllocator`), discounting their spill cost (`* 0.5`) and re-emitting them at each use site instead of spilling to stack slots.
3. **Loop-Priority Coalescing & Deterministic Caller-Saved Coloring**: `MirRegisterAllocator::coalesce()` processes move/two-address candidates in descending `loopDepth` order, and `selectColors()` iterates sorted register IDs deterministically while preferring caller-saved registers before callee-saved ones.
4. **x86-64 SIB Addressing Synthesis**: `MirInstructionSelector::selectBlock()` activates `X86AddressingModeMatcher` via `setOwnedAddressingModeMatcher()` / `resolveAddressingModeMatcher()` to fold `ADD`/`SUB`/`SHL`/`MUL`/`IMUL` address trees into `[base + index*scale + disp32]` memory operands and erase dead intermediate arithmetic instructions.

### Measured Results (Release Build)

#### `mega_stress.c` (`.text` Size & Compile Time)
| Mode | `.text` Size | `.text` Reduction vs `-O0` | Wall Time (`-j 1`) | Wall Time (`-j 2`) |
|---|---:|---:|---:|---:|
| `-O0` | `34,540 B` | — | `0.13s` | `~0.09s` |
| `-O1` | `16,506 B` | **-52.2%** | `0.13s` | `~0.09s` |
| `-O2` | `16,506 B` | **-52.2%** | `0.13s` | `~0.09s` |
| `-Os` | `16,506 B` | **-52.2%** | `0.13s` | `~0.09s` |
| `-O2 -g` | `16,506 B` | **-52.2%** | `0.13s` | `~0.09s` |

---

## 10. RISC-V 64 Full-Corpus Lowering & x86-64 / Target Peephole Code-Size Optimizations

Building on Milestone 3 (`perf/riscv-movaddr-and-text-size`), backend lowering and target peephole optimization were expanded across two areas:
1. **RISC-V 64 Full-Corpus Instruction Selection (`RiscV64TargetInstructionSelector`)**: Added `MOV_ADDR` lowering via `selectMOV()`, dedicated 32/64-bit integer shift lowering (`selectShift()`), unary `NEG`/`NOT` lowering (`selectUnary()`), and out-of-range immediate fallback (`selectImmFallback()` / `materializeImm()`), enabling full compilation of `examples/mega_stress.c` (`148/148` functions).
2. **x86-64 & `MirTargetPeepholePass` Code-Size Optimizations**:
   - **Compare-and-Branch Fusion & Fallthrough Elision/Inversion (`X86_64TargetInstructionSelector::selectBR_COND()`)**: Fuses `CMP`/`TEST` + `SETcc` feeding `BR_COND` directly into `Jcc` and elides or inverts fallthrough jumps based on block layout order.
   - **Compact Zeroing (`XOR32zero` / `XOR64zero`)**: Intercepts integer zero `MOV`s in `X86_64TargetInstructionSelector::selectMOV()` and encodes 2-byte `xorl` zeroing in `X86_64InstructionEncoder`.
   - **Cross-Class Self-Move & Intra-Block Dead-Write Elimination (`MirTargetPeepholePass`)**: Eliminates redundant same-bank self-moves (`tryEliminateSelfMove()`) and intra-block register writes overwritten before any intervening read (`tryEliminateDeadWrite()`).

### Measured Results: `ezc` vs `gcc 13.3.0` vs `clang-17` (LLVM `17.0.6`)

- **Workload**: `examples/mega_stress.c` (`3,623 LOC`, `148 functions`).
- **Environment**: 2 vCPUs, Release build, 1 warmup + 5 timed runs.

#### `x86_64-linux-gnu`
| Compiler & Flags | Median (ms) | p95 (ms) | KLOC/s | Peak RSS (KB) | `.text` (B) | Notes |
|---|---:|---:|---:|---:|---:|---|
| `ezc -O0 -j 2` | `90.94` | `91.41` | `39.84` | `37,884` | `31,281` | Down from `34,540 B` |
| `ezc -O2 -j 1` | `120.94` | `121.49` | `29.96` | `36,612` | `13,887` | Down from `16,506 B` (`-15.9%`) |
| `ezc -O2 -j 2` | **`95.19`** | `95.28` | **`38.06`** | `37,236` | **`13,887`** | **3.48x faster than `gcc -O2`**, **2.86x faster than `clang-17 -O2`** |
| `ezc -O2 -g -j 2` | `99.39` | `100.08` | `36.45` | `38,104` | `13,887` | Full DWARF debug info |
| `gcc 13.3.0 -O2` | `331.13` | `332.59` | `10.94` | `33,232` | `9,863` | Local GCC baseline |
| `clang-17 -O2` (LLVM `17.0.6`) | `272.41` | `282.24` | `13.30` | `84,860` | `6,623` | Local Clang/LLVM baseline |

#### `riscv64-linux-gnu`
| Compiler & Flags | Median (ms) | p95 (ms) | KLOC/s | Peak RSS (KB) | `.text` (B) | Notes |
|---|---:|---:|---:|---:|---:|---|
| `ezc rv64 -O0 -j 2` | `91.36` | `92.68` | `39.66` | `38,884` | `34,760` | Full `148/148` functions |
| `ezc rv64 -O2 -j 1` | `131.73` | `132.02` | `27.50` | `37,364` | `19,116` | Single-threaded `-O2` |
| `ezc rv64 -O2 -j 2` | **`101.47`** | `102.27` | **`35.70`** | `38,104` | `19,116` | **2.45x faster than `clang-17 rv64 -O2`** |
| `ezc rv64 -O2 +zba,+zbb,+zbc,+zbs -j 2` | **`102.49`** | `103.20` | **`35.35`** | `37,976` | **`17,800`** | `-1,316 B` (`-6.9%`) vs base `-O2`; **2.36x faster than `clang-17 rv64 -O2 +zba..zbs`** |
| `clang-17 rv64 -O0` | `162.06` | `163.24` | `22.36` | `82,304` | `23,014` | Local Clang/LLVM baseline |
| `clang-17 rv64 -O2` | `248.73` | `249.13` | `14.57` | `89,688` | `7,092` | Local Clang/LLVM baseline |
| `clang-17 rv64 -O2 +zba..zbs` | `241.51` | `250.69` | `15.00` | `89,512` | `6,864` | Local Clang/LLVM Bitmanip baseline |

---

## 11. x86-64 & RISC-V 64 Code-Size Optimizations

Building on Section 10 (`perf/code-size-x86-riscv`), both x86-64 and RISC-V 64 backends received targeted code-size optimizations across instruction selection, encoding, branch relaxation, ELF section alignment, and machine peephole passes:
1. **RISC-V 64 `.text` Alignment & Reserved-Register Correctness (`RiscV64ElfBinaryDesc`, `RiscV64RegisterAllocator`)**: Aligned `.text` to 4 bytes with `0x00` padding instead of x86-style 16-byte `0x90` padding (`Helpers::ObjectFormat::CreateElfSections`), and reserved ABI non-allocatable GPRs (`x0`/`zero`, `x3`/`gp`, `x4`/`tp`) via `MirRegisterAllocator::collectTargetReservedRegs()`.
2. **x86-64 `BranchRelaxer` Integration & Compact `simm8` Immediate Encoding (`X86_64CodeEmitter`, `X86_64TargetInstructionSelector`)**: Wired `BranchRelaxer` into `X86_64CodeEmitter` (with `getEmitMarker()`/`resolveEmitMarker()` for post-relaxation DWARF/relocation offsets) to emit 2-byte `rel8` short branches whenever in range; added `simm8` ALU/CMP encoding forms and `trySelectAluImmFold()` immediate folding.
3. **RISC-V 64 Compare-and-Branch Fusion, `simm12` Immediate Folding & Load-Extension Folding (`RiscV64TargetInstructionSelector`)**: Fused integer comparisons feeding `BR_COND` into single `BEQ`/`BNE`/`BLT`/`BGE`/`BLTU`/`BGEU` instructions, folded `simm12` immediates via `trySelectAluImmFold()`, and folded single-use `ZEXT`/`SEXT` chains into narrowing loads (`LBU`/`LHU`/`LWU`/`LB`/`LH`/`LW`).
4. **Cross-Target Machine Peephole Extensions (`MirTargetPeepholePass`)**: Extended self-move (`MV` / `ADDI64ri rd, rd, 0`), dead-write (RISC-V flagless ALU and immediate producers), and conditional branch-inversion-over-fallthrough elimination across both x86-64 and RISC-V 64.

### Measured Results: `ezc` vs `gcc 13.3.0` vs `clang-17`

- **Workload**: `examples/mega_stress.c` (`3,623 LOC`, `148 functions`).
- **Environment**: Release build, 1 warmup + 5 timed runs (median).

#### `x86_64-linux-gnu`
| Compiler & Flags | Median (ms) | KLOC/s | Peak RSS (KB) | `.text` (B) | Notes |
|---|---:|---:|---:|---:|---|
| `ezc -O0 -j 2` | `95.00` | `38.14` | `37,892` | `28,247` | Down from `31,281 B` (`-9.7%`) |
| `ezc -O2 -j 1` | `127.92` | `28.32` | `36,564` | `12,011` | Single-threaded `-O2` |
| `ezc -O2 -j 2` | **`96.52`** | **`37.54`** | `37,312` | **`12,011`** | Down from `13,887 B` (`-13.5%`); **3.33x faster than `gcc -O2`**, **2.76x faster than `clang-17 -O2`** |
| `gcc 13.3.0 -O2` | `321.45` | `11.27` | `33,748` | `9,863` | Local GCC baseline |
| `clang-17 -O2` | `266.37` | `13.60` | `87,344` | `9,615` | Local Clang/LLVM baseline |

#### `riscv64-linux-gnu`
| Compiler & Flags | Median (ms) | KLOC/s | Peak RSS (KB) | `.text` (B) | Notes |
|---|---:|---:|---:|---:|---|
| `ezc rv64 -O0 -j 2` | `95.04` | `38.12` | `38,992` | `32,028` | Down from `34,760 B` (`-7.9%`) |
| `ezc rv64 -O2 -j 2` | **`104.44`** | **`34.69`** | `38,176` | **`13,176`** | Down from `19,116 B` (`-31.1%`); **2.40x faster than `clang-17 rv64 -O2`**, gap vs Clang cut by **65.7%** |
| `ezc rv64 -O2 +zba..zbs -j 2` | **`101.06`** | **`35.85`** | `38,044` | **`12,316`** | Down from `17,800 B` (`-30.8%`); **2.44x faster than `clang-17 rv64 -O2 +zba..zbs`**, gap vs Clang cut by **69.0%** |
| `clang-17 rv64 -O2` | `250.96` | `14.44` | `91,240` | `10,076` | Local Clang/LLVM baseline |
| `clang-17 rv64 -O2 +zba..zbs` | `246.18` | `14.72` | `91,136` | `9,848` | Local Clang/LLVM Bitmanip baseline |

#### Parallel Determinism Verification (`-j 1 == -j 2 == -j 4`)
| Target & Flags | Object SHA-256 |
|---|---|
| `x86_64-linux-gnu -O2` | `d3d12cc12f701934c871b27bab258d1238013da60cf8bbb0bd0ccdb03805fe4b` |
| `riscv64-linux-gnu -O2` | `5bce0e51a531e901b9a9ecc8ad4f588e3261e59edcee1148f77c5850c1fa3097` |
| `riscv64-linux-gnu -O2 +zba..zbs` | `a030f6f120ede63b385d6a7970e1f7a8a6d2e55d4e676b9527034e71f8045586` |

---

## 12. SQLite 3.54.1 Amalgamation Benchmark & Optimization (`perf/sqlite-amalgamation-compilation`)

To stress-test `ezc` on a large, real-world C11 codebase, we compiled the full **SQLite 3.54.1 amalgamation** (`sqlite3.c`, **271,131 LOC**, **9.58 MB**, **2,578 functions**) on both **Linux (WSL2, 8 vCPUs)** and **Windows 11 (16 logical cores)** and compared `ezc` (`RelWithDebInfo`) against local **GCC** (`gcc 14.3.0` on WSL; MinGW `gcc 15.2.0` on Windows). *(Note: LLVM/Clang was not installed on the benchmark host; GCC serves as the reference production compiler on both platforms.)*

### 12.1 Compilation Flags
- **Linux (WSL)**: `ezc --hosted -O{0,1,2} -j {1,2,4,8} -D SQLITE_THREADSAFE=0 -D SQLITE_OMIT_LOAD_EXTENSION sqlite3.c -o sqlite3.o`
- **Windows**: `ezc.exe --hosted -O{0,1,2} -j {1,2,4,8} -D SQLITE_OS_OTHER=1 -D SQLITE_DISABLE_INTRINSIC=1 -D SQLITE_THREADSAFE=0 -D SQLITE_OMIT_LOAD_EXTENSION sqlite3.c -o sqlite3.obj`

### 12.2 Correctness Fixes & Optimization Pillars
1. **C11 Frontend & Lowering Fixes**:
   - Memoized mutually-recursive struct pointer mapping in `CFrontendTypeMapper` to avoid exponential traversal on SQLite's `sqlite3`/`Parse`/`Vdbe`/`Expr`/`Select` type graphs.
   - Preserved user-defined `-D` macros across `ChibiccWrapper::setHostedMode()` calls via a dedicated `m_userMacros` list.
   - Added floating-point `ND_NEG` (`FSUB` from `-0.0`), typed fallback `RET` (pointer/float/aggregate), aggregate `ND_COND`/`ND_CAST` pointer pass-through, `MirReference` materialization via `MOV_ADDR` in `ND_ASSIGN`/`ND_RETURN`/`ND_COND`/binary ops, sub-32-bit signed integer `SEXT` before `SITOFP`, and `ND_FOR`/`ND_DO` `brk_label`/`cont_label` registration.
2. **Backend Lowering & Encoding Fixes**:
   - Allowed 0-argument void indirect `CALL` in `MirVerifierPass`, disambiguated void indirect calls in `LegalizeCallAction` and `CFrontendFunctionLowerer`, and materialized floating-point immediates (`MOV64ri`/`STORE64`/`LOAD64` and 32-bit equivalents) in `X86_64TargetInstructionSelector::selectMOV`/`selectCMP` along with FPR register-class assignment in `selectPHI`.
3. **Compile-Time & Code-Size Optimizations**:
   - **Full Pruned SSA + Dead-PHI Pruning + Per-Function State Reset (`NonSsaToSsaPass`)**: Compute dense bitset `liveIn` sets over upward-exposed (non-local) registers, gate dominance-frontier PHI insertion on exact `liveIn` membership, clear `m_result` between functions, and iteratively prune zero-use PHI chains. Collapsed `sqlite3VdbeExec` from `56.51 MB → 117 KB` (**481× smaller**).
   - **O(I + V log V) Sweep-Line Spill Rewriter, Stack-Slot Coloring & Direct Move-Spill Folding (`LinearScanStrategy::allocate`)**: Replaced the O(I × V) per-instruction `allocatedVRegs` scan with sorted active-interval sweep pointers, reused stack spill slots across disjoint spilled intervals (shrinking `sqlite3VdbeExec`'s stack frame from `86 KB` to compact `disp8(%rbp)` slots), and folded spilled `IsMove` instructions to single-scratch reload+store (or complete elimination when source and destination share a slot).
   - **O(1) Reverse Terminator Scan (`X86_64TargetInstructionSelector::selectPHI`)**: Scan predecessor blocks backwards from `end()` instead of forwards from `begin()`, and skip self-moves.
   - **Dense RA Threshold & Mega-Function Linear-Scan Fallback (`MirRegisterAllocator`, `GraphColoringStrategy`)**: Raised `SparseGraphThreshold` from `1024 → 4096` and delegated extreme CFG outliers (`> 400` basic blocks, e.g. `sqlite3VdbeExec`) to `LinearScanStrategy` while retaining full Chaitin-Briggs graph coloring for all normal functions.
   - **Longest-Processing-Time-First (LPT) Parallel Scheduling (`CompilationPipeline`)**: Dispatch largest functions first to `parallelFor` workers while preserving deterministic `0..M-1` diagnostic/telemetry merge order.

### 12.3 Before vs After Optimization (`sqlite3.c`, WSL Linux & Windows)
| Metric | Before (Baseline) | Round 1 (Semi-Pruned SSA) | **Round 2 (Pruned SSA + Slot Coloring + Move-Spill Folding)** | Total Improvement |
|---|---:|---:|---:|---:|
| WSL `ezc -O0 -j 1` compile time | `63.751 s` | `5.410 s` | **`4.588 s`** | **13.9× faster** |
| WSL `ezc -O0 -j 4` compile time | `51.424 s` | `3.775 s` | **`2.875 s`** | **17.9× faster** |
| WSL `ezc -O1 -j 4` compile time | `> 150 s` (timeout) | `10.313 s` | **`3.143 s`** | **> 47× faster** |
| WSL `ezc -O2 -j 4` compile time | `> 150 s` (timeout) | `10.495 s` | **`3.249 s`** | **> 46× faster** |
| WSL `.text` size (`-O0`) | `68,942,461 B` (68.9 MB) | `3,801,853 B` (3.80 MB) | **`1,705,965 B` (1.71 MB)** | **40.4× smaller (-97.5%)** |
| WSL `.text` size (`-O1`) | — | `3,237,042 B` (3.24 MB) | **`1,100,386 B` (1.10 MB)** | **62.7× smaller vs baseline** |
| WSL `.text` size (`-O2`) | — | `3,315,218 B` (3.32 MB) | **`1,175,954 B` (1.18 MB)** | **Within 12.4% of `gcc -O2` (`1.05 MB`)** |
| WSL `sqlite3VdbeExec` `.text` | `56,510,741 B` (56.5 MB) | `2,106,836 B` (2.11 MB) | **`117,479 B` (117 KB)** | **481× smaller (-99.79%)** |
| Windows `ezc -O2 -j 4` compile | `> 150 s` (timeout) | `10.098 s` | **`3.039 s`** | **11.1× faster than MinGW `gcc -O2`** |
| Windows `ezc -O2` `.text` | — | `3,296,056 B` (3.30 MB) | **`1,159,864 B` (1.16 MB)** | **Within 17.5% of MinGW `gcc -O2` (`0.99 MB`)** |

### 12.4 Full Compile-Time & Size Comparison: `ezc` vs `gcc` (Post-Round 2, WSL Linux & Windows)
Object sizes and SHA-256 digests are bit-for-bit identical across `-j 1` and `-j 4` on both platforms.

#### Linux (WSL2, 8 vCPUs) — `ezc` vs `gcc 14.3.0`
| Compiler | Opt | `-j 1` (s) | `-j 4` (s) | Object (B) | `.text` (B) | Compile Speed vs GCC | `.text` Ratio vs GCC |
|---|---|---:|---:|---:|---:|---:|---:|
| `ezc` | `-O0` | `4.588` | **`2.875`** | `2,678,320` | `1,705,965` | **1.74× faster** | `1.47×` |
| `gcc 14.3.0` | `-O0` | `5.008` | — | `1,549,440` | `1,159,590` | `1.00×` | `1.00×` |
| `ezc` | `-O1` | `5.585` | **`3.143`** | `2,061,496` | **`1,100,386`** | **4.47× faster** | `1.36×` |
| `gcc 14.3.0` | `-O1` | `14.050` | — | `1,174,704` | `811,691` | `1.00×` | `1.00×` |
| `ezc` | `-O2` | `5.857` | **`3.249`** | `2,137,616` | **`1,175,954`** | **9.18× faster** | **`1.12×`** |
| `gcc 14.3.0` | `-O2` | `29.822` | — | `1,422,552` | `1,046,147` | `1.00×` | `1.00×` |

#### Windows 11 (16 cores) — `ezc.exe` vs MinGW `gcc 15.2.0`
| Compiler | Opt | `-j 1` (s) | `-j 4` (s) | Object (B) | `.text` (B) | Compile Speed vs GCC | `.text` Ratio vs GCC |
|---|---|---:|---:|---:|---:|---:|---:|
| `ezc.exe` | `-O0` | `4.268` | **`2.613`** | `2,302,871` | `1,691,790` | **2.34× faster** | `1.56×` |
| `gcc 15.2.0` | `-O0` | `6.126` | — | `1,351,582` | `1,084,808` | `1.00×` | `1.00×` |
| `ezc.exe` | `-O1` | `5.112` | **`2.960`** | `1,689,531` | **`1,083,032`** | **5.31× faster** | `1.43×` |
| `gcc 15.2.0` | `-O1` | `15.731` | — | `986,460` | `758,112` | `1.00×` | `1.00×` |
| `ezc.exe` | `-O2` | `5.475` | **`3.039`** | `1,766,375` | **`1,159,864`** | **11.08× faster** | **`1.17×`** |
| `gcc 15.2.0` | `-O2` | `33.661` | — | `1,206,617` | `987,344` | `1.00×` | `1.00×` |

### 12.5 Runtime Benchmark (WSL Linux, Linked SQLite Core Workload)
Workload: 100,000 iterations of `sqlite3_stricmp`, `sqlite3_strnicmp`, `sqlite3_strglob`, `sqlite3_strlike`, and `sqlite3_keyword_check` via `tests/SqliteTestHarness/sqlite_harness_driver.c` (1 warmup + 3 timed runs, exact checksum verification):

| Compiler | Opt | Linked Binary (B) | Median Runtime (ms) | Min Runtime (ms) | vs `ezc -O0` |
|---|---|---:|---:|---:|---:|
| `ezc` | `-O0` | `2,325,872` | `70.12` | `69.97` | `1.00×` |
| `ezc` | `-O1` | `1,719,664` | **`40.51`** | **`40.07`** | **`1.73× faster`** |
| `ezc` | `-O2` | `1,793,392` | `44.19` | `44.06` | `1.59× faster` |

---

## 13. Remaining Optimization Roadmap

Completed in Milestone 1:
- **Sparse Bitset Liveness (`FunctionLivenessData` + backward worklist)** — implemented in `LivenessAnalysisPass`.
- **Scalable Sparse Interference Graph (`> 1024` nodes)** — implemented in `RegisterAllocatorCtx::ScratchState`.
- **Deterministic Parallel Per-Function Code Emission** — implemented in `EmissionEngine`.

Completed in Milestone 2:
- **Dominator Tree & Natural Loops** — implemented in `CodeFlowAnalysisPass`.
- **CFG Simplification** — implemented in `MirCfgSimplifyPass`.
- **SSA Alias & Escape Analysis** — implemented in `MirAliasAnalysisPass`.
- **GVN / CSE, Constant Folding & Worklist DCE (`OPT-01`)** — implemented in `MirGvnPass`.
- **Loop-Invariant Code Motion (`OPT-02`)** — implemented in `MirLicmPass`.

Completed in Milestone 3:
- **Loop-Depth Weighted Spill Costs, Loop-Priority Coalescing & Caller-Saved Coloring (`OPT-03`)** — implemented in `MirRegisterAllocator` and `LinearScanStrategy`.
- **Cross-Block Rematerialization** — implemented in `MirRegisterAllocator`, `LinearScanStrategy`, `X86_64RegisterAllocator`, and `RiscV64RegisterAllocator`.
- **x86-64 SIB Addressing Mode Synthesis** — implemented in `X86AddressingModeMatcher` and `MirInstructionSelector`.

Completed in `perf/riscv-movaddr-and-text-size`:
- **RISC-V 64 `MOV_ADDR`, Shift, Unary & Immediate-Fallback Lowering** — implemented in `RiscV64TargetInstructionSelector`.
- **x86-64 Compare-and-Branch Fusion, Fallthrough Elision/Inversion & `XOR32zero`/`XOR64zero`** — implemented in `X86_64TargetInstructionSelector` and `X86_64InstructionEncoder`.
- **Cross-Class Self-Move & Intra-Block Dead-Write Elimination** — implemented in `MirTargetPeepholePass`.

Completed in `perf/code-size-x86-riscv`:
- **RISC-V 64 4-Byte `.text` Alignment & Reserved-Register Enforcement** — implemented in `RiscV64ElfBinaryDesc`, `Helpers::ObjectFormat::CreateElfSections`, and `RiscV64RegisterAllocator`.
- **x86-64 `BranchRelaxer` Short-Branch (`rel8`) Emission & `simm8`/ALU Immediate Folding** — implemented in `X86_64CodeEmitter`, `BranchRelaxer`, and `X86_64TargetInstructionSelector`.
- **RISC-V 64 Compare-and-Branch Fusion, `simm12` Immediate Folding & Load-Extension Folding** — implemented in `RiscV64TargetInstructionSelector`.
- **Cross-Target Machine Peephole Extensions (RISC-V Self-Move, Dead-Write & Fallthrough Branch Inversion)** — implemented in `MirTargetPeepholePass`.

Remaining future work:
1. **Middle-End & Backend Code-Size / Loop Optimizations**: Native aggregate SROA (`FE-01`), live-range splitting across control-flow edges, and cross-block store/load elimination to close the remaining `.text` gap vs `gcc -O2`.
2. **Parallel Frontend**: Extending concurrency beyond the per-function MIR backend and code emission to C parsing/lowering if single-file frontend time becomes a bottleneck.
