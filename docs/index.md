# EzPacker Architecture & Design Manual

**Version:** `1.0.0-rc.1`

This manual explains **what EzPacker does**, **why it is structured around a single in-place Intermediate Representation (`EzMir`)**, and **how every subsystem collaborates** from source parsing and build-time DSL code generation down to binary ELF64/PE-COFF emission, code virtualization, and cross-OS linking. Every diagram, pass sequence, and contract below is extracted directly from the C++20 source tree.

---

## 1. System Overview & Layer Dependency Graph

EzPacker is organized into **12 C++/C library and executable directories** plus verification, benchmarking, and visual inspection tooling:

![EzPacker End-to-End Architecture](assets/architecture-overview.svg)

### Strict Acyclic Layering

| Tier | Subprojects | Allowed Internal Dependencies | Key Architectural Rule |
| :---: | :--- | :--- | :--- |
| **0** | `LibBf` (`LibBF` target) | *None* (pure C99) | Host-independent arbitrary-precision IEEE-754 soft-float backing `FlexFloat`. |
| **1** | `EzCore` | `LibBF` (+ vendored `EzLib`, `libtommath`) | Shared PMR memory, containers, numbers, diagnostics, `TargetTriple`, format-neutral `DebugInfo`, `ThreadPool`. |
| **2** | `EzMir` | `EzCore` (+ `foonathan::lexy`, generated tables) | **Hard Firewall:** Must **never** link or `#include` `EzTriple` or `EzTargets`, nor contain target/ABI literals (`CheckTargetAbstractionLint.cmake`). |
| **2 (Build)** | `EzDsl` (`EzDslCli`) | `EzCore`, `foonathan::lexy`, target `*Dsl` plugins | Runs at CMake build time to generate C++20 `constexpr` tables for `EzMir` and `EzTargets`. |
| **3** | `EzCodeEmitter` | `EzMir`, `EzCore` | Format writers (`Elf64Writer`, `CoffWriter`), debug emitters (`Dwarf5Emitter`, `CodeViewEmitter`), and `CodeSection` streams. |
| **3** | `EzProtector` | `EzCodeEmitter`, `EzMir`, `EzCore` | Kahn-scheduled SSA obfuscation, tiered VM bytecode compiler, and C/ASM runtime (`EzProtectorRuntime`). |
| **4** | `EzTriple` | `EzMir`, `EzCore`, `EzCodeEmitter` | Shared backend passes (`Legalizer`, `AbiLowerer`, `InstructionSelector`, `RegisterAllocator`, `FrameLowerer`, `BlockLayout`, `TargetPeephole`) + `TargetTransformInfoAdapter`. |
| **5** | `EzTargets` (`X86_64`, `RiscV64`) | `EzTriple`, `EzCodeEmitter`, `EzMir`, `EzCore` | Concrete DSL specs (`targets/<arch>/*`) + thin C++ target hooks (addressing modes, encoders, branch relaxers, relocations). |
| **6** | `EzCompiler` (`ezc`) | `EzTargets`, `EzTriple`, `EzProtector`, `EzCodeEmitter`, `EzMir`, `EzCore`, `edg_frontend` | Top-level driver, in-process EDG C11/C++20* lowerer, LPT `-j N` parallel pipeline, `ProtectorRuntimeBuilder`, JSON telemetry. |
| **6** | `EzLinker` (`ez-ld`) & `EzMusl` | `EzCore` | Cross-OS system-linker discovery/invocation, SjLj `EzExceptionRuntime`, and bundled `musl` 1.2.5 (`libEzMusl.a` / `EzMusl.lib`). |

---

## 2. How the Single Unified IR (`EzMir`) Lowers In Place

Most production compilers maintain two distinct IR trees (e.g., LLVM IR vs. MachineIR, or GCC GIMPLE vs. RTL) and pay a full translation/allocation tax when crossing the middle-end/backend boundary. EzPacker avoids that translation cost by designing `EzMir` to hold **both** high-level target-agnostic operations and low-level physical machine instructions inside the same intrusive `MirFunction` container:

![Unified In-Place IR Progression](assets/unified-ir-progression.svg)

### State Transitions Across Pipeline Stages

| Aspect | Stage 1: Raw MIR (`EDG` / `MirParser`) | Stage 2: Middle-End SSA (`--emit-mir`) | Stage 3: Legalized MIR (`--emit-legalized-mir`) | Stage 4: Lowered MIR (`--emit-lowered-mir` / `-S`) | Stage 5: Binary Object (`-o`) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Instructions** | Generic `MirInstructionOpCode` (`ALLOC`, `LOAD`, `STORE`, `ADD`, `CMP_*`, `BR_COND`) | Generic opcodes + `PHI` nodes | Target-legal generic opcodes + `PUSH_ARG`/`POP_ARG` + libcall `CALL`s | `MirTargetInstructionDesc` bound (`ADD64rr`, `ADDI64ri`, etc.) | Encoded machine bytes inside `CodeSection` |
| **Registers** | Non-SSA virtual registers (`MirRegisterRef`) | Pruned SSA virtual registers | Legal-width virtual registers | Physical CPU registers (`rax`, `xmm0`, `x10`/`a0`, `v0`) | Hardware encoding bits (REX/VEX/ModRM or RV64 `rd`/`rs1`/`rs2`) |
| **PHI Nodes** | None (or explicit if parsed from `.mir`) | Inserted by `NonSsaToSsaPass` | Preserved (widened if needed via `.lad`) | **Eliminated inside `MirInstructionSelectorPass`** via critical-edge splitting & cycle-free parallel edge copies | Gone |
| **Local Stack** | `ALLOC` creates `StackFrameObject` slots | `-O1/-O2/-Os`: promoted by `MirMem2RegPass`<br>`-O0`: kept on stack for `-g` | Additional `StackFrameObject`s added for ABI stack args/SRET | Spill slots allocated by RA; `MirFrameLowererPass` resolves `%stack[N]` to `[FP/SP + disp]` | Concrete stack displacements + `.eh_frame` / `.pdata` / `DW_OP_fbreg` |

---

## 3. Exact Optimization & Lowering Pass Matrix (`CompilationPipeline.cpp`)

The table below reflects the **exact** execution order in `EzCompiler/src/CompilationPipeline.cpp`:

| Order | Stage | Pass | `-O0` | `-O1` | `-Os` | `-O2` | Notes |
| ---: | :--- | :--- | :---: | :---: | :---: | :---: | :--- |
| 1 | Module | `MirInlinerPass` | — | **Yes** (25/100) | — | **Yes** (45/180/800) | Bottom-up direct-call inliner + dead internal function pruning; skipped at `-Os` to prevent code bloat. |
| 2 | Verify | `MirVerifierPass` | **Yes** | **Yes** | **Yes** | **Yes** | Checks arity, bitwidths, terminators, and CFG invariants per function. |
| 3 | Middle-End | `CodeFlowAnalysisPass` | **Yes** | **Yes** | **Yes** | **Yes** | Builds preds/succs, RPO, Cooper-Harvey-Kennedy dominators, and natural loops (`MirAliasAnalysisPass` also registered). |
| 4 | Middle-End | `MirMem2RegPass` | — | **Yes** | **Yes** | **Yes** | Promotes non-escaping scalar `ALLOC` slots prior to SSA renaming. Skipped at `-O0` so `-g` preserves local stack slots. |
| 5 | Middle-End | `NonSsaToSsaPass` | **Yes** | **Yes** | **Yes** | **Yes** | Pruned SSA construction (dominance-frontier `PHI` placement + renaming). |
| 6 | Middle-End | `MirCfgSimplifyPass` | — | **Yes** | **Yes** | **Yes** | Folds constant branches, threads jumps, merges linear blocks, removes unreachable blocks. |
| 7 | Middle-End | `MirGvnPass` | — | **Yes** | **Yes** | **Yes** | Dominator-scoped GVN/CSE, constant/copy propagation, local load forwarding, worklist DCE. |
| 8 | Middle-End | `MirLicmPass` | — | — | — | **Yes** | Innermost-first loop-invariant code motion; queries `IMirTargetTransformInfo::isLegalImmediate` to avoid hoisting cheap rematerializable constants. |
| 9 | Middle-End | `MirGvnPass` *(post-LICM)* | — | — | — | **Cond** | Runs only when `MirLicmPass` modified the function; preserves cached CFG analysis. |
| 10 | Middle-End | `MirLoopRotatePass` | — | — | — | **Yes** | Rotates top-tested `while` loops into guarded bottom-tested `do-while` loops (1 branch/iter). |
| 11 | Middle-End | `MirIndVarStrengthReducePass` | — | — | — | **Yes** | Rewrites affine `iv * stride` multiplies into additive latch `PHI` accumulators using `FlexInt`. |
| 12 | Middle-End | `MirPeepholePass` | — | **Yes** | **Yes** | **Yes** | Algebraic identities, `FlexInt`/`FlexFloat` folding, TTI-guarded pow2 div/rem shifts, redundant move/jump cleanup. |
| 13 | Middle-End | `MirCfgSimplifyPass` *(cleanup)* | — | **Cond** | **Cond** | **Cond** | Runs if GVN, loop passes, or Peephole mutated the function, followed by `CodeFlowAnalysisPass` + `LivenessAnalysisPass`. |
| *Barrier* | *Protection* | *`EzProtector::ProtectionPipeline`* | *Opt* | *Opt* | *Opt* | *Opt* | *Runs only when `--ezprot-profile` or `--ezprot_debug` is set (serial module barrier).* |
| 14 | Legalize | `MirFunctionSignatureLegalizerPass` | **Yes** | **Yes** | **Yes** | **Yes** | Lowers function entry/return signatures (`SRET` hidden pointer for `>8B` structs, `POP_ARG`/`END_ARG`). |
| 15 | Legalize | `MirLegalizerPass` | **Yes** | **Yes** | **Yes** | **Yes** | Worklist legalization driven by `.lad` action tables, `.lrd` rewrite rules, and `TargetLibcallRegistry`. |
| 16 | Lowering | `MirAbiLowererPass` | **Yes** | **Yes** | **Yes** | **Yes** | Maps args/returns/varargs onto `.ezcc` pre-colored physical registers and `%stack[N]` slots (`Win64`, `SysV_AMD64`, `LP64D`). |
| 17 | Lowering | `MirInstructionSelectorPass` | **Yes** | **Yes** | **Yes** | **Yes** | Eliminates `PHI`s (critical-edge split + parallel copy cycle breaking), runs maximal-munch `.isf` matching + target C++ selectors (x86 SIB folding, RVV `vsetvli` caching). |
| 18 | Lowering | `MirRegisterAllocatorPass` | **LinScan** | **Color+Coal** | **Color+Coal** | **Color+Coal** | `-O0`: `LinearScanStrategy` (no coalescing). `-O1/-O2/-Os`: Chaitin-Briggs `GraphColoringStrategy` + integrated George/Briggs coalescing. |
| 19 | Lowering | `MirFrameLowererPass` | **Yes** | **Yes** | **Yes** | **Yes** | Finalizes aligned stack layout, lowers `ALLOC`/`DALLOC`, emits prologue/epilogue, resolves `%stack[N]` to `[FP/SP + disp]`. |
| 20 | Lowering | `MirBlockLayoutPass` | — | **Yes** | **Yes** | **Yes** | Orders basic blocks to maximize fall-through branches. |
| 21 | Lowering | `MirTargetPeepholePass` | — | **Yes** | **Yes** | **Yes** | Eliminates post-RA identity moves and target machine redundancies. |

---

## 4. Build-Time DSL Meta-Compilation (`EzDsl`)

`EzDsl` replaces macro-heavy code generation with **8 dedicated Lexy grammars** (plus 2 embedded sub-grammars: `register_bank` inside `.tdesc` and `ENCODING` inside `.idf`) feeding **10 specialized C++ emitters**:

![EzDsl Meta-Compiler Matrix](assets/dsl-codegen-matrix.svg)

Because `.tdesc` and `.lad` capture pointer width, register banks, displacement types, and per-opcode/type legality, `EzTriple::TargetTransformInfoAdapter` exposes that generated metadata through `EzMir::IMirTargetTransformInfo` automatically — zero hand-written middle-end target hooks are needed when adding a new CPU backend.

---

## 5. Deterministic Multi-Core Compilation (`-j N`)

Large single-file C projects (like the 250k+ LOC `sqlite3.c` amalgamation) contain thousands of functions with heavily skewed sizes. `CompilationPipeline` parallelizes compilation without sacrificing deterministic binary output:

![Deterministic Parallel Pipeline](assets/parallel-pipeline.svg)

---

## 6. IR-Level Protection & Self-Protected Runtime (`EzProtector`)

Rather than packing stripped binaries post-link (which corrupts unwind tables and requires per-OS binary rewriting), `EzProtector` transforms SSA `EzMir` at a module barrier right before backend legalization:

![EzProtector Architecture](assets/ezprotector-architecture.svg)

- **`ezc --ezprot-profile <light|balanced|maximum>`** runs the full compile -> protect -> lower -> runtime self-protection -> `ez-ld` link workflow and outputs a **linked protected executable**.
- **`ez-protect`** is a standalone inspection utility (`--list-passes`, `--describe-platform`, `--plan`) for auditing policies, topological schedules, and OS anti-debug probes without compiling source files.

---

## 7. Compile-Time vs. Link-Time Runtime Contract

A frequent source of confusion in compiler codebases is where runtime helper symbols originate versus where their machine code lives:

| Mechanism | Subproject | Phase | What It Actually Does |
| :--- | :--- | :--- | :--- |
| **`TargetLibcallRegistry`** | `EzTriple/Libcall/` | Compile time (Legalizer) | **Metadata only.** Maps `LibcallKind` (e.g. `i128` division, software FP, bulk memory ops) + target ABI to external symbol names (`__divti3`, `memcpy`, etc.) so `LegalizeLibcallAction` can emit `CALL` instructions. |
| **`EzMusl` (`libEzMusl.a` / `EzMusl.lib`)** | `EzMusl/` | Compile headers + Link time | Stages pure-CMake `musl` 1.2.5 headers (+ `compat_include/stdarg.h`) for `ezc --hosted`, and provides the static C11/POSIX archive + Linux `crt1.o` or Win32 `kernel32.dll` shims for `ez-ld --hosted`. |
| **`EzExceptionRuntime`** | `EzLinker/runtime/` | Link time (default unless `--no-exception-rt`) | Thread-local SjLj frame stack (`__ez_setjmp`/`__ez_longjmp` in Win64, SysV x86_64, and RV64GC assembly) + `EzCore::RttiTypeDescriptor` matching (`__ez_throw`, `__ez_catch_matches`). |
| **`EzProtectorRuntime`** | `EzProtector/runtime/` | Link time (`ezc --ezprot-profile` or `ez-ld --ezprot`) | Freestanding C + Win32/Linux assembly runtime providing SplitMix64/Xoshiro256**, CRC32C/FNV-1a/SHA-256 guard networks, polymorphic string decryptors, Fast/Hardened VM interpreters, Win32 indirect syscalls/VEH, and Linux anti-DBI checks. |
| **`EzStd.mir`** | `EzLinker/runtime/EzStd.mir` | Source reference | Pure-MIR freestanding implementations of `@memcpy`, `@memset`, `@bzero`, `@memmove`, `@memcmp`, `@abort`, `@exit` (reference `.mir` module; not auto-archived by CMake). |

---

## 8. 1.0 Scope & Honest Implementation Boundaries

- **ISO C11 (Production-Ready):** Full freestanding and hosted (`EzMusl`) C11 support — structs/unions/bitfields, `<8B` register returns and `>8B` hidden `__sret` returns, VLAs/`__builtin_alloca` (`DALLOC`), GNU statement expressions, sparse array initializers, and `-g` DWARF v5 / CodeView CV8 debug info. Verified against YARPGen differential fuzzing, 20 hosted `EzMusl` suites, live `qemu-riscv64` execution, `gdb` breakpoint/locals inspection, and 250k+ LOC SQLite 3.54.
- **C++20 (Experimental in `1.0.0-rc.1`):** EDG runs in `--c++20 --g++` mode and lowers POD classes, namespaces, `constexpr`, references, default arguments, and `extern "C"`. Full Itanium/MSVC vtables, RAII destructors, and C++ exception lowering are scheduled for `1.1.x`.
- **MIR Exception Lowering (`TRY`/`THROW`/`CATCH`):** `EzExceptionRuntime` implements the full SjLj runtime and ISel lowers `THROW` -> `__ez_throw` and `CATCH` -> `__ez_get_current_exception`; however, `selectTRY` on `X86_64` and `RiscV64` currently emits a direct jump into `%try_body` without auto-emitting `__ez_try_enter`/`__ez_setjmp` setup (tracked for `1.1.x` C++ EH completion).

---

## 9. Component Guides & API Reference

- **Foundation:** [EzCore](../EzCore/README.md) · [LibBf](../LibBf/README.md)
- **IR & Meta-Compiler:** [EzMir](../EzMir/README.md) · [EzDsl](../EzDsl/README.md)
- **Backends & Binary Emission:** [EzTriple](../EzTriple/README.md) · [EzTargets](../EzTargets/README.md) · [EzCodeEmitter](../EzCodeEmitter/README.md)
- **Drivers, Security & Runtimes:** [EzCompiler](../EzCompiler/README.md) · [EzProtector](../EzProtector/README.md) · [EzLinker](../EzLinker/README.md) · [EzMusl](../EzMusl/README.md)
- **Verification, Benchmarks & UI:** [tests](../tests/README.md) · [tools](../tools/README.md) · [web](../web/README.md)
- **Doxygen C++ API Docs:** Run `cmake --build build --target docs` (when Doxygen is installed) to regenerate `docs/doxygen/index.html` from `docs/Doxyfile`.
