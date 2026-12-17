# EzTriple

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzTriple` (shared library) | **Dependencies:** `EzMir`, `EzCore`, `EzCodeEmitter`

`EzTriple` is EzPacker's target-independent backend lowering framework. It owns the shared algorithms that lower generic SSA `EzMir` into physical-register, frame-resolved machine MIR — parameterized entirely by `EzDsl`-generated `TargetDesc` tables and thin virtual hooks overridden in `EzTargets`.

---

## Actual Backend Lowering Pipeline

Orchestrated across Stage 2 (`Legalization`) and Stage 3 (`TargetLowering`) of `EzCompiler::CompilationPipeline`:

```mermaid
flowchart TD
    In["Generic SSA EzMir (from EzMir Middle-End or EzProtector)"] --> Sig["1. MirFunctionSignatureLegalizerPass (SRET hidden ptr, POP_ARG / END_ARG)"]
    Sig --> Leg["2. MirLegalizerPass (.lad actions + .lrd strength rules + TargetLibcallRegistry)"]
    Leg --> Gate1{"--emit-legalized-mir?"}
    Gate1 -->|"No"| ABI["3. MirAbiLowererPass (.ezcc Win64 / SysV_AMD64 / LP64D physregs & %stack[N])"]
    ABI --> ISel["4. MirInstructionSelectorPass (PHI edge-copy destruction + .isf maximal munch + SIB/RVV)"]
    ISel --> RA{"5. MirRegisterAllocatorPass"}
    RA -->|"-O0"| Lin["LinearScanStrategy (fast, no coalescing)"]
    RA -->|"-O1 / -O2 / -Os"| Col["GraphColoringStrategy (Chaitin-Briggs + George/Briggs coalescing)"]
    Lin --> Frame["6. MirFrameLowererPass (ALLOC/DALLOC layout, prologue/epilogue, [FP/SP + disp])"]
    Col --> Frame
    Frame --> OptChk{"Opt != -O0?"}
    OptChk -->|"Yes"| Layout["7. MirBlockLayoutPass (fall-through block ordering)"]
    Layout --> TPeep["8. MirTargetPeepholePass (post-RA physical-reg cleanup)"]
    OptChk -->|"-O0"| Out["Lowered Machine MIR (--emit-lowered-mir / -S / EzCodeEmitter)"]
    TPeep --> Out
```

---

## Compile-Time `TargetLibcallRegistry` vs. Link-Time Runtimes

```mermaid
flowchart LR
    Illegal["Unsupported Hardware Op (e.g. i128 SDIV, bulk memory op)"] --> Act["LegalizeLibcallAction"]
    Act --> Reg["TargetLibcallRegistry (metadata only: LibcallKind + ABI -> symbol & signature)"]
    Reg --> Call["Emits MIR CALL @__divti3 / @memcpy"]
    Call --> Link{"Resolved at Link Time (ez-ld)"}
    Link -->|"--hosted"| Musl["EzMusl (libEzMusl.a / EzMusl.lib)"]
    Link -->|"Default"| Exc["EzExceptionRuntime (SjLj __ez_throw / __ez_catch_matches)"]
    Link -->|"--ezprot / ezc --ezprot-profile"| Prot["EzProtectorRuntime"]
    Link -->|"Pure-MIR reference"| Std["EzLinker/runtime/EzStd.mir"]
```

`TargetLibcallRegistry` (`include/Libcall/`) **never** synthesizes function bodies — it strictly maps `(LibcallKind, ABI)` to external symbol names and parameter/return types during `MirLegalizerPass`.

---

## Sub-Components

### 1. Target Descriptors & TTI Adapter (`include/Descriptors/`)
- **`TargetDesc`:** Aggregates DSL-generated register banks/classes, instruction metadata, legalizer matrices, calling conventions, and factory hooks (`createInstructionSelector`, `createAddressingModeMatcher`, `createLegalizer`, `createFrameLowerer`, `createRegisterAllocator`).
- **`TargetTransformInfoAdapter`:** Concrete implementation of `EzMir::IMirTargetTransformInfo` backed by `TargetDesc` + `LegalizerInfo`. Bridges target legality and register counts back into `EzMir` without `EzMir` ever seeing target headers.
- **`TargetBinaryDesc`, `BasicBinaryDesc`, `TargetRelocationResolver`, `TargetExtensionSet`:** Object-format traits (`ELF`, `COFF`, `MachO`), ISA feature bitsets (`sse2`, `avx2`, `rv64v`, `zba`/`zbb`), and byte-level displacement patchers.

### 2. Legalizer (`include/Legalizer/`)
- **`MirFunctionSignatureLegalizerPass` & `MirLegalizerPass`:** Worklist-driven legalization engine executing `LegalizeCallAction`, `LegalizeReturnAction`, `LegalizeWidenScalarAction`, `LegalizeNarrowScalarAction`, `LegalizeBitcastAction`, `LegalizeLibcallAction`, and declarative `.lrd` rewrite rules until every type and operation is native to the target.

### 3. ABI Lowering (`include/AbiLowerer/`)
- **`MirAbiLowererPass`:** Interprets `.ezcc` calling-convention descriptors (`Win64`, `SysV_AMD64`, `LP64D`) to lower `PUSH_ARG`, `POP_ARG`, `PUSH_RET`, `POP_RET`, `VA_START`/`VA_ARG`, and `>8B` hidden `__sret` pointers into moves between virtual registers, **pre-colored physical registers**, and `StackFrameObject` (`%stack[N]`) slots.

### 4. Instruction Selection & PHI Destruction (`include/InstructionSelector/`)
- **`MirInstructionSelectorPass`:**
  1. **SSA `PHI` Elimination:** Splits critical `PHI` edges (`splitCriticalPhiEdges`), breaks lost-copy/swap cycles (`eliminatePhiParallelCopyCycles`), and delegates parallel edge-copy emission to target `selectPHI`.
  2. **Pattern Selection:** Runs bottom-up maximal-munch `.isf` matching alongside target C++ hooks (`MirAddressingModeMatcher` for x86 SIB `[base + idx*scale + disp32]`, RISC-V compare-branch fusion and RVV `vsetvli` caching) and assigns concrete `MirRegisterClass`es to virtual registers.

### 5. Dual-Strategy Register Allocator (`include/RegisterAllocator/`)
- **`MirRegisterAllocatorPass` & `MirRegisterAllocator`:** Supports two pluggable `RegisterAllocationStrategy` implementations:
  - **`LinearScanStrategy` (`-O0`):** Single-pass interval scan with coalescing disabled for minimal debug-build latency.
  - **`GraphColoringStrategy` (`-O1`, `-O2`, `-Os`):** Chaitin-Briggs interference-graph coloring with **integrated George/Briggs copy coalescing** (there is no separate standalone coalescer pass), target constant rematerialization (`isRematerializable`), caller-saved call clobbers, sub-register aliasing, and `%stack[N]` spill insertion.

### 6. Frame Lowering, Block Layout & Machine Peepholes (`include/FrameLowerer/`, `include/Passes/`)
- **`MirFrameLowererPass`:** Computes aligned frame layout, lowers static `ALLOC` and dynamic `DALLOC` (`alloca`/VLAs), inserts target prologues/epilogues, and rewrites abstract `%stack[N]` references into concrete `[FP/SP + disp]` operands.
- **`MirBlockLayoutPass` (`!= -O0`):** Orders basic blocks along fall-through edges to eliminate redundant jumps.
- **`MirTargetPeepholePass` (`!= -O0`):** Cleans up post-RA physical-register self-moves and target redundancies.

---

## Tests (`tests/EzTripleTestSuite/`)

13 GoogleTest targets (`T_LibcallRegistry`, `T_MirAbiLowerer`, `T_MirFrameLowerer`, `T_MirInstructionSelector`, `T_MirLegalizer`, `T_MirRegisterAllocator`, `T_MirRegisterCoalescer`, `T_MirTargetPeepholePass`, `T_RiscV64RelocationResolver`, `T_RiscV64TargetDesc`, `T_TargetExtensionSet`, `T_X86_64RelocationResolver`, `T_X86_64TargetDesc`):

```bash
ctest --test-dir build -R "^T_(LibcallRegistry|MirAbiLowerer|MirFrameLowerer|MirInstructionSelector|MirLegalizer|MirRegisterAllocator|MirRegisterCoalescer|MirTargetPeepholePass|RiscV64RelocationResolver|RiscV64TargetDesc|TargetExtensionSet|X86_64RelocationResolver|X86_64TargetDesc)$" --output-on-failure
```
