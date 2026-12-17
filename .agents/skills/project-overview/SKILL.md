---
name: project-overview
description: Auto-updating high-level resume of EzPacker's architecture, components, binaries, invariants, and test/CI status. Read this first at the start of any task to understand what the project does without scanning files, and update it whenever architecture, targets, CLI, version, invariants, or test counts change.
---

# EzPacker Project Resume (Source-Verified & Auto-Updating)

> **Last synced from C++ source:** `1.0.0-rc.1` (`feat/1.0-release-readiness`)  
> **Full visual architecture manual:** [`docs/index.md`](../../../docs/index.md) (plus `docs/assets/*.svg`)  
> **Rule:** Any agent that adds/removes a subproject, target architecture, pass, CLI flag, DSL dialect, version bump, invariant, or CTest count **must** update this file in the same commit (`edit-rules`).

## What EzPacker Is (1-Minute Summary)
EzPacker is a self-contained **C++20 native compiler, code-protection, and linking toolchain**. It compiles **ISO C11** (production-ready, freestanding & hosted), **experimental C++20** (EDG POD/namespaces/`constexpr`/refs/default args/`extern "C"`), and textual **`.mir`** directly into **ELF64 (`.o`)** / **PE-COFF (`.obj`)** objects and linked executables — using **one unified in-place IR (`EzMir`)**, **no external assembler** (`as`/`ml64`), a build-time **8-dialect / 10-generator DSL meta-compiler (`EzDsl`)**, a bundled cross-OS **`musl` 1.2.5 (`EzMusl`)**, and a pre-legalization **IR obfuscation & tiered bytecode VM engine (`EzProtector`)**.

## Exact End-to-End Pipeline (`EzCompiler/src/CompilationPipeline.cpp`)
```text
.c/.cpp (in-process EDG) or .mir (EzMir::MirParser)
  -> Module Pre-Pass (-O1/-O2 only; skipped at -O0/-Os): MirInlinerPass (-O1: 25/100; -O2: 45/180/800)
  -> Stage 0 (Verify): MirVerifierPass
  -> Stage 1 (EzMir Middle-End, 100% target-agnostic via IMirTargetTransformInfo):
       CodeFlowAnalysisPass (+ MirAliasAnalysisPass)
       -> [!= -O0: MirMem2RegPass]  (skipped at -O0 so local ALLOC StackFrameObjects survive for -g!)
       -> NonSsaToSsaPass           (runs at ALL opt levels, including -O0)
       -> [!= -O0: MirCfgSimplifyPass -> MirGvnPass
            -> (-O2 only: MirLicmPass -> cond MirGvnPass -> MirLoopRotatePass -> MirIndVarStrengthReducePass)
            -> MirPeepholePass -> cond MirCfgSimplifyPass -> CodeFlowAnalysisPass -> LivenessAnalysisPass]
       (Inspection gate: --emit-mir)
  -> [Optional Serial Module Barrier when --ezprot-profile / --ezprot_debug active]:
       EzProtector::ProtectionPipeline (9 PostSsaMir obfuscation passes + PreLoweringMir tiered VM)
  -> Stage 2 (EzTriple Legalization):
       MirFunctionSignatureLegalizerPass -> MirLegalizerPass (.lad matrix + .lrd rules + TargetLibcallRegistry)
       (Inspection gate: --emit-legalized-mir)
  -> Stage 3 (EzTriple + EzTargets Target Lowering):
       MirAbiLowererPass (.ezcc Win64 / SysV_AMD64 / LP64D)
       -> MirInstructionSelectorPass (PHI destruction via critical-edge split & parallel copy cycle breaking + .isf + SIB/RVV)
       -> MirRegisterAllocatorPass (-O0: LinearScan, no coalescing | -O1/-O2/-Os: Chaitin-Briggs GraphColoring + George/Briggs coalescing)
       -> MirFrameLowererPass (ALLOC/DALLOC layout, prologue/epilogue, %stack[N] -> [FP/SP + disp])
       -> [!= -O0: MirBlockLayoutPass -> MirTargetPeepholePass]
       (Inspection gate: --emit-lowered-mir / -S)
  -> Stage 4 (EmissionEngine + EzCodeEmitter + EzTargets Encoders/BranchRelaxers):
       Parallel CodeSection node streams (-j >= 2) -> Elf64Writer (.o) / CoffWriter (.obj) + Dwarf5Emitter / CodeViewEmitter
  -> Stage 5 (EzLinker ez-ld, or automatic ProtectorRuntimeBuilder when --ezprot-profile is set):
       Links system linker + EzMusl (--hosted) + EzExceptionRuntime (default) + self-protected EzProtectorRuntime
```

## Component Map (Verified Against Source & CMake)
| Folder | CMake Targets | Actual Contents & Role |
| :--- | :--- | :--- |
| `LibBf/` | `LibBF` | Vendored Fabrice Bellard `libbf` + `softfp` (`LIMB_LOG2=64`, C99 shared lib) backing `FlexFloat`. |
| `EzCore/` | `EzCore` | `<memory_resource>` PMR helpers, `IntrusiveLinkedList`, `DenseBitSet` (`computeLiveIn`), `NameRegistry`, `FlexInt` (`libtommath`), `FlexFloat` (`LibBF`), `SourceManager`, `DiagnosticCollector` (+ `DiagnosticThreadBufferGuard`), `TargetTriple`, format-neutral `DebugInfo`, `RttiTypeDescriptor`, `ThreadPool` & `parallelFor`. Links `LibBF`, `libtommath`, `EzLogger` (`EzLib`). |
| `EzMir/` | `EzMir` | Unified IR (`MirBuilderContext`, `MirFunction`, `MirBlock`, `MirInstruction`, `MirOperand`: `Integer`/`Float`/`Register`/`Memory`/`Reference`/`RuntimeSymbol`), `types.tyf` & `instructions.irdf`, Lexy `MirParser`/`MirPrinter`, `IMirTargetTransformInfo`, 4 analysis passes (`CodeFlow`, `Liveness`, `Alias`, `Verifier`) & 9 transform passes (`Inliner`, `Mem2Reg`, `NonSsaToSsa`, `CfgSimplify`, `Gvn`, `Licm`, `LoopRotate`, `IndVarStrengthReduce`, `Peephole`). **Note:** No SSA-destruction pass lives in `EzMir` (`PHI`s lower in `EzTriple` ISel). |
| `EzDsl/` | `EzDslLexer`, `EzDslSema`, `EzDslCodeGenerators`, `EzDslCliLib`, `EzDslCli` | **8 top-level dialects** (`.tyf`, `.irdf`, `.tdesc` [embeds `RegisterDefLang`], `.ezcc`/`.ccd`, `.idf` [embeds `EncodingDefLang`], `.lad`, `.lrd`, `.isf`) driving **10 C++20 `constexpr` generators** (`--emit-type-table`, `--emit-instructions`, `--emit-registers`, `--emit-target-desc`, `--emit-calling-conv`, `--emit-target-instructions`, `--emit-target-encodings`, `--emit-legalizer`, `--emit-rules`, `--emit-instruction-selector`). |
| `EzTriple/` | `EzTriple` | `TargetDesc`, `TargetTransformInfoAdapter` (auto-implements `IMirTargetTransformInfo` from `.tdesc`+`.lad`), `TargetLibcallRegistry` (compile-time symbol metadata only), Legalizer, `MirAbiLowerer`, `MirInstructionSelector` (incl. `PHI` destruction), `MirRegisterAllocator` (`LinearScanStrategy` & `GraphColoringStrategy` w/ integrated coalescing), `MirFrameLowerer`, `MirBlockLayoutPass`, `MirTargetPeepholePass`. |
| `EzTargets/` | `EzTargets<T>`, `EzTargets<T>Dsl`, `EzTargets<T>Registration` | `X86_64` (`SysV_AMD64` ELF64 & `Win64` COFF, SSE–AVX2, `X86AddressingModeMatcher`, `BranchRelaxer`) and `RiscV64` (`LP64D` ELF64, RV64GCV + `rv64c` + `zba`/`zbb`/`zbc`/`zbs`, `vsetvli` caching, `RiscV64BranchRelaxer`). Each target has 6 DSL specs under `EzTargets/<T>/targets/<t>/`. |
| `EzCodeEmitter/` | `EzCodeEmitter` | PMR `CodeSection` node stream (`Data`/`Label`/`Align` -> `finalize()`), `CodeEmitterContext`, `TargetCodeRelocationType`, abstract `GenericCodeEmitter`, `Elf64Writer`, `CoffWriter` (incl. `NRELOC_OVFL`), `Dwarf5Emitter`, `CodeViewEmitter`. |
| `EzCompiler/` | `EzCompilerLib`, `ezc` | CLI driver, in-process EDG (`EdgWrapper`, `EdgTypeMapper`, `EdgFrontendAdapter`, `EdgFunctionLowerer`), LPT `-j N` parallel pipeline, `ProtectorRuntimeBuilder`, `PipelineTelemetry`, `EmissionEngine`. |
| `EzProtector/` | `EzProtectorLib`, `ez-protect`, `EzProtectorRuntime`, `EzProtectorPlatformSupport`, `EzProtectorRuntimeProtected` | 13 Kahn-scheduled passes (`HotLoopExclusion`, `ObfuscationPlanner`, `StringEncrypt`, `ConstEncrypt`, `Mba`+`NonLinearMba`, `BiOpaque`, `SvpAntiDse`, `CFF`, `InstMutate`, `VirtualizationPlanner`/`VmBytecodeEngine` [`Fast` 32-bit reg VM & `Ultra` 256-bit hybrid VM], `AntiDisasm`, `IntegrityEngine`, `SectionEncrypt`) + freestanding C & Win32/Linux ASM runtime. |
| `EzLinker/` | `EzLinkerLib`, `ez-ld`, `EzExceptionRuntime` | `SystemLinkerDetector` + `EzLinkerDriver` (`lld-link`/`link`/`ld.lld`/`ld.gold`/`ld.bfd`/`ld`/`clang`/`gcc`), SjLj `EzExceptionRuntime` (Win64/SysV/RV64GC asm `__ez_setjmp`/`__ez_longjmp`), reference `runtime/EzStd.mir`. |
| `EzMusl/` | `EzMusl`, `EzMusl_StageHeaders`, `EzMusl_crt1` | Bundled `third_party/musl` 1.2.5 + `mallocng` (`libEzMusl.a` / `EzMusl.lib`), pure-CMake header staging (`include/musl` + `include/musl-compat`), Linux `crt1.o`, and 6 Win32 `kernel32.dll` subsystem files (`win32_{crt,syscall,mman,setjmp,thread,stubs}.c`). |
| `docs/` | `docs` / `doxygen` | Architecture manual (`docs/index.md`), 5 SVG diagrams (`docs/assets/*.svg`), `docs/Doxyfile`, and `docs/xml_web/` (indexed by `web/server`). |
| `tests/`, `tools/`, `web/` | 169 CTest targets | 14 test suites (unit, E2E, QEMU RV64, DWARF5/CodeView/GDB, YARPGen, 250k+ LOC `sqlite3.c`), `tools/ezc_bench/`, and Express/TS + React 18/Monaco visual workbench (`web/`). |

## Main Binaries (`build/bin/`)
- **`ezc`** — Compiler driver (`-O0/-O1/-O2/-Os`, `-j N`, `--target`, `--hosted`/`-ffreestanding`, `-g`, `--emit-mir`, `--emit-legalized-mir`, `--emit-lowered-mir`, `-S`, `--ezprot-profile <light|balanced|maximum>`, `--ezprot_debug`, `--time-passes`, `--dump-pipeline-json`). **Important:** When `--ezprot-profile` is set, `ezc` runs `ProtectorRuntimeBuilder` (self-protecting 5 C runtime files and invoking `ez-ld`) to emit a **linked protected executable**, not a `.o`/`.obj`!
- **`ez-ld`** — Cross-OS linker driver (`--hosted`, `--freestanding`, `--musl-path`, `--no-exception-rt`, `--ezprot`, `--protector-runtime`, `--linker`, `-g`, `--dry-run`).
- **`ez-protect`** — Standalone policy/platform/schedule **inspector** (`--target`, `--profile`, `--seed`, `--list-passes`, `--describe-platform`, `--plan`, `--ezprot_debug`). Does **not** compile or transform files directly.
- **`EzDslCli`** — Build-time DSL-to-C++20 code generator and AST/symbol dumper.

## Critical Invariants & Honest Boundaries (Don't Break These)
1. **`EzMir` target firewall:** `EzMir` links only `EzCore;foonathan::lexy` and must NEVER include `EzTriple`/`EzTargets` or contain `"Win64"`, `"SysV_AMD64"`, `"x86_64"`, `"riscv64"` string literals. Verify `cmake -P CMake/CheckTargetAbstractionLint.cmake` == **0 violations**.
2. **Out-of-source builds & Windows `PATH`:** Configure in `build/` (`cmake -B build -G Ninja`); on Windows MSYS2 UCRT64, prepend `C:\msys64\ucrt64\bin;$PWD\build\bin` to `PATH`.
3. **Deterministic `-j N`:** Workers clamp to `min(jobs, M, max(1, totalInsts/500))`, sort LPT (`std::stable_sort`), run in private `monotonic_buffer_resource` arenas + private `WorkerBackendInstances`, and flush diagnostics, telemetry, and parallel `CodeSection`s in `0..M-1` order.
4. **RISC-V 64 invariants:** `Elf64Writer` sets `e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`); `RiscV64RegisterAllocator` permanently reserves `x0`, `x1` (`ra`), `x3` (`gp`), `x4` (`tp`); `RiscV64FrameLowerer` forces `s0`+`ra` save/restore on non-leaf functions; 4-byte `JAL` maps `BranchRel32` -> `R_RISCV_JAL` (`17`, addend `0`); symbolic addresses use `LUI`+`ADDI` (`R_RISCV_HI20`/`R_RISCV_LO12_I`); x86 `-4` PC-rel addend in `EmissionEngine` is strictly scoped to `EM_X86_64`.
5. **`EzMusl` POSIX macros:** Hosted C files calling POSIX APIs (`strdup`, `fdopen`, etc.) require `#define _POSIX_C_SOURCE 200809L` before `#include`s.
6. **1.0 Scope boundaries:** ISO C11 is production-ready; C++20 is experimental (POD/namespaces/`constexpr`/refs/default args/`extern "C"`); `EzExceptionRuntime` SjLj + `THROW`/`CATCH` lowering exist, while `selectTRY` in ISel currently jumps directly into `%try_body` without auto-emitting `__ez_try_enter`/`__ez_setjmp`; `EzStd.mir` is a reference `.mir` file not auto-archived by CMake.
7. **CI triggers:** `.github/workflows/ci.yml` runs on pushes to `master` or `workflow_dispatch`; `.github/workflows/release.yml` runs on `v*` tags.

## Verification & Benchmark Baseline
- **CTest:** Linux CI `165/165` PASS (~4.4 s, incl. 6 live `qemu-riscv64` + live `gdb` DWARF5 smoke + 20 `EzMusl`); Windows CI `167/167` PASS (~17.7 s); Local w/ SQLite 3.54 `169/169` PASS.
- **Performance vs GCC (Windows x86_64, `bench_workload.c`):** `ezc` ME+BE compile is **15.7% faster at `-O1`** (25.3 vs 30.0 ms) and **24.0% faster at `-O2`** (38.0 vs 50.0 ms); `-O2` hot run is 12.75 ms vs GCC 10.54 ms (1.21x).
