# EzTriple

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzTriple` (shared library)

Target-generic backend lowering framework bridging target-agnostic `EzMir` to concrete CPU architectures in `EzTargets`.

## Problem It Solves
Every CPU architecture needs legalization, calling-convention lowering, instruction selection, register allocation, block layout, target peepholes, and stack-frame synthesis. Implementing those pipelines separately per architecture duplicates thousands of lines of subtle compiler logic. `EzTriple` implements the shared algorithms once and parameterizes them via DSL-generated `TargetDesc` tables.

## Sub-Components

### 1. Target Descriptors & TTI Bridge (`Descriptors/`)
- **Problem:** `EzMir` cannot depend on `EzTriple`/`EzTargets`, while `EzTriple` and `EzCodeEmitter` need unified access to register files, subtarget ISA extensions, binary format hooks, and relocations.
- **How it works:**
  - `TargetDesc`: Base class holding register info, instruction tables, legalizer info, calling conventions, and binary descriptors.
  - `TargetTransformInfoAdapter`: Implements `EzMir::IMirTargetTransformInfo` by querying DSL-generated `TargetDesc` + `LegalizerInfo` (pointer size, legal widths, shift/div legality, addressing-mode foldability, immediate rematerialization cost).
  - `TargetExtensionSet`: Bitset of enabled ISA extensions (e.g., `SSE2`, `AVX2`, `BMI2`, `RVV`, `Zba`/`Zbb`).
  - `TargetBinaryDesc` / `BasicBinaryDesc` & `TargetRelocationResolver`: Abstract object-format conventions (ELF64 vs COFF) and symbolic relocation kind resolution.

### 2. Legalizer (`Legalizer/`)
- **Problem:** Frontends and middle-end passes emit operations on arbitrary types (`i1`, `i8`, `i16`, `i128`, wide vectors, unsupported divides/bitcasts) that a target CPU cannot execute directly.
- **How it works:**
  - `LegalizerInfo` + `LegalityQuery`: Queries DSL-generated `.lad` matrices returning `LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, or `LOWER`.
  - `MirFunctionSignatureLegalizerPass`: Legalizes function parameters and return values before body legalization.
  - `MirLegalizerPass` + `MirLegalizer` + `InsertionTracker`: Worklist-driven rewriter invoking `LegalizeWidenScalarAction`, `LegalizeNarrowScalarAction`, `LegalizeBitcastAction`, `LegalizeCallAction`, `LegalizeReturnAction`, `LegalizeLibcallAction`, and `.lrd` rewrite rules until every instruction is legal.

### 3. Libcall Registry (`Libcall/`)
- **Problem:** Operations with no native hardware instruction (e.g., `i128` division, soft-float ops, `memcpy`/`memset`) must lower into runtime library calls whose symbol names and signatures differ across ABIs.
- **How it works:** `TargetLibcallRegistry` maps `LibcallKind` enums to target-specific symbol names and `LibcallSignature` descriptors consumed by `LegalizeLibcallAction`.

### 4. ABI & Calling Convention Lowering (`AbiLowerer/`)
- **Problem:** `CALL`, `RET`, incoming arguments, variadic `va_list` register save areas, and aggregate returns must obey platform-specific rules (Win64 4-reg + 32-byte shadow space vs SysV 6-reg + 8-XMM vs RISC-V LP64D).
- **How it works:** `MirAbiLowererPass` / `MirAbiLowerer` walks DSL-generated `CallingConvDesc` tables, assigning arguments/returns to physical registers or stack slots, inserting callee-return copies, and lowering `VA_START`/`VA_ARG` and hidden `__sret` pointers.

### 5. Instruction Selector (`InstructionSelector/`)
- **Problem:** Legalized generic MIR opcodes must map to target-specific machine instructions while folding memory addressing modes (`[base + idx*scale + disp]`) to avoid bloated address-calculation sequences.
- **How it works:**
  - `MirInstructionSelectorPass` / `MirInstructionSelector`: Runs bottom-up pattern matching using DSL-generated `.isdf` matchers with target-specific fallback hooks.
  - `MirAddressingModeMatcher`: Target-extensible matcher that folds `ADD`/`SHL`/constant displacements into memory operands during selection.

### 6. Register Allocator & Coalescer (`RegisterAllocator/`)
- **Problem:** Mapping an unbounded set of SSA virtual registers onto finite physical registers (respecting caller-saved clobbers across `CALL`, fixed-register constraints like x86 `RAX`/`RDX` for `DIV` or `RCX` for shifts, and sub-register aliasing) without excessive spilling or slow graph-coloring compile times.
- **How it works:**
  - `MirRegisterAllocatorPass` / `MirRegisterAllocator` / `RegisterAllocationStrategy`: Runs pre-RA copy coalescing to eliminate redundant `MOV`s, computes live intervals from `LivenessAnalysisPass`, and executes a PMR-arena-backed Linear Scan allocator with bitmask scratch-register tracking, interval splitting, and spill-slot insertion into `MirFunctionStackFrame`.

### 7. Post-ISel / Post-RA Passes (`Passes/`)
- **`MirTargetPeepholePass`**: Removes redundant `MOV r, r`, folds trivial load/store/immediate pairs, and cleans up coalescer/RA artifacts.
- **`MirBlockLayoutPass`**: Orders basic blocks to maximize fall-through on hot loop/branch edges and minimize unconditional `JMP` instructions.

### 8. Frame Lowerer (`FrameLowerer/`)
- **Problem:** Virtual stack-frame indices (`MirFunctionStackFrame`) must become concrete `SP`/`FP`-relative offsets, aligned prologues/epilogues, callee-saved register spills, dynamic stack allocations (`DALLOC`), and unwind info (`.pdata`/`.xdata` or `.eh_frame`).
- **How it works:** `MirFrameLowererPass` / `MirFrameLowerer` computes final frame size + stack alignment, rewrites frame-index operands to physical base+offset memory operands, and delegates prologue/epilogue synthesis to the target's `FrameLowerer`.

## Tests (`tests/EzTripleTestSuite`)
13 GoogleTest binaries:
`T_LibcallRegistry`, `T_MirAbiLowerer`, `T_MirFrameLowerer`, `T_MirInstructionSelector`, `T_MirLegalizer`, `T_MirRegisterAllocator`, `T_MirRegisterCoalescer`, `T_MirTargetPeepholePass`, `T_RiscV64RelocationResolver`, `T_RiscV64TargetDesc`, `T_TargetExtensionSet`, `T_X86_64RelocationResolver`, `T_X86_64TargetDesc`.

```bash
ctest --test-dir build -R "^T_(LibcallRegistry|MirAbiLowerer|MirFrameLowerer|MirInstructionSelector|MirLegalizer|MirRegisterAllocator|MirRegisterCoalescer|MirTargetPeepholePass|RiscV64RelocationResolver|RiscV64TargetDesc|TargetExtensionSet|X86_64RelocationResolver|X86_64TargetDesc)$" --output-on-failure
```
