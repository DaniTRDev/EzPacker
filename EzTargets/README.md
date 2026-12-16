# EzTargets

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzTargetsX86_64`, `EzTargetsX86_64Registration`, `EzTargetsRiscV64`, `EzTargetsRiscV64Registration`

Concrete CPU architecture backends combining `EzDsl`-generated tables with thin target-specific C++ hooks for lowering, frame layout, branch relaxation, encoding, and relocations.

## Problem It Solves
Isolates every ISA-specific detail (variable-length x86 REX/ModRM/VEX encoding, Win64 vs SysV prologues, RISC-V 20-bit/12-bit PC-relative relocations, RVV 1.0 vector ops) behind `EzTriple` and `EzCodeEmitter` interfaces so adding a new CPU architecture never touches `EzMir`.

## Shared Per-Target Sub-Component Architecture
Every target under `EzTargets/<Arch>/` implements the same modular layout:

1. **DSL Specifications (`targets/<arch>/`)**: `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf` compiled by `EzDslCli` into `build/EzTargets/<Arch>/generated/`. Automatically generates register banks, opcode metadata, ISel matchers, legalizer action tables, calling conventions, and `IMirTargetTransformInfo` hooks.
2. **Lowering & ISel Hooks (`Lowering/`, `InstructionSelector/`)**: Handles target-specific idioms that don't fit pure 1-to-1 pattern trees (e.g., flag-producing comparisons, division/remainder register constraints, SIMD shuffles, and addressing-mode matching).
3. **Register Allocator Hooks (`RegisterAllocator/`)**: Supplies architecture-specific register classes, fixed-register constraints, and spill/reload instruction synthesis.
4. **Frame Lowerer (`FrameLowerer/`)**: Emits target prologues/epilogues, stack-probe/alignment logic, callee-saved register save/restore sequences, `DALLOC` dynamic stack adjustments, and platform unwind metadata (Win64 `.pdata`/`.xdata` SEH or SysV `.eh_frame` CFI).
5. **Instruction Encoder & Code Emitter (`Encoding/`, `CodeEmitter/`)**: Translates selected target `MirInstruction`s into machine-code bytes using the DSL-generated `.edf` tables and records symbolic fixups.
6. **Branch Relaxer (`BranchRelaxation/`)**: Iteratively widens short relative branches when jump distances exceed their immediate range until basic-block offsets reach a fixed point.
7. **Binary Descriptors & Relocation Resolver (`Descriptors/`, `Relocation/`)**: Maps MIR symbol references and PC-relative/GOT/PLT accesses to ELF64 or PE/COFF relocation types.
8. **Static Registration (`*Registration` target)**: Self-registers the target with `EzCompiler`'s `TargetResolver` at startup so targets can be linked selectively.

## Supported Architectures

### `X86_64/` (`x86_64`)
- **ABIs & Formats:** System V AMD64 (`X86_64ElfBinaryDesc`, ELF64) and Microsoft x64 / Win64 (`X86_64CoffBinaryDesc`, PE/COFF with 32-byte shadow space & SEH unwind).
- **Sub-components:** `X86_64Lowering`, `X86_64TargetInstructionSelector`, `X86AddressingModeMatcher` (folds `[base + idx*scale + disp]` SIB addressing), `X86_64RegisterAllocator`, `X86_64FrameLowerer`, `X86_64InstructionEncoder` (REX/VEX/ModRM/SIB/disp/imm), `X86_64CodeEmitter`, `BranchRelaxer` (`rel8` -> `rel32` widening), `X86_64RelocationResolver` (RIP-relative `REL32`/`PC32`, `PLT32`, `ADDR64`).
- **ISA Coverage:** Full GPR 64/32/16/8 scalar, x87-free SSE/SSE2/AVX 128/256-bit vectors, BMI/shift/div/imul, RIP-relative globals, `DALLOC`.

### `RiscV64/` (`riscv64`)
- **ABI & Format:** LP64D (`RiscV64ElfBinaryDesc`, Linux ELF64).
- **Sub-components:** `RiscV64Lowering`, `RiscV64TargetInstructionSelector`, `RiscV64RegisterAllocator`, `RiscV64FrameLowerer`, `RiscV64InstructionEncoder` (fixed 32-bit R/I/S/B/U/J + 16-bit C compressed formats), `RiscV64CodeEmitter`, `RiscV64BranchRelaxer` (inverts out-of-range conditional branches over a `JAL` trampoline), `RiscV64RelocationResolver` (`R_RISCV_PCREL_HI20`/`LO12`, `R_RISCV_CALL_PLT`, `R_RISCV_64`).
- **ISA Coverage:** RV64I/M/A/F/D/C, Bitmanip (`Zba`/`Zbb`/`Zbc`/`Zbs`), 128/256-bit RVV 1.0 vector lowering, DWARF v5 register mapping.

## Adding a New Target (e.g., `ARM32` / `AArch64`)
1. Create `EzTargets/<Arch>/` with `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf`.
2. Wire `EzDslCli` generation in `EzTargets/<Arch>/CMakeLists.txt` — `TargetDesc` and `IMirTargetTransformInfo` are generated automatically from `.tdf` + `.lad`.
3. Implement `Lowering`, `TargetInstructionSelector`, `RegisterAllocator`, `FrameLowerer`, `InstructionEncoder`, `BranchRelaxer`, `CodeEmitter`, `RelocationResolver`, `*BinaryDesc`, and `Registration`.
4. Register the target in `EzTargets/CMakeLists.txt` and `EzCompiler`.
5. Run `cmake -P cmake/CheckTargetAbstractionLint.cmake` to verify 0 target leaks into `EzMir`.

## Tests
- `EzTripleTestSuite`: `T_X86_64TargetDesc`, `T_X86_64RelocationResolver`, `T_RiscV64TargetDesc`, `T_RiscV64RelocationResolver`, `T_TargetExtensionSet`.
- `EzCodeEmitterTestSuite`: `T_X86_64Encoding`, `T_X86_64CodeEmitter`, `T_RiscV64Encoding`, `T_RiscV64CodeEmitter`.
- `EzCompilerEndToEndTests`: Win64 + SysV runtime tests, x86_64 & RISC-V 64 ELF validators (+ optional `qemu-riscv64` live execution), `DebugSmoke_Dwarf5_RiscV64`, and `T_DebugInfoEmission` (x86_64 + riscv64).

```bash
ctest --test-dir build -R "X86_64|RiscV64" --output-on-failure
```
