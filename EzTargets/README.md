# EzTargets

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzTargetsX86_64`, `EzTargetsX86_64Registration`, `EzTargetsRiscV64`, `EzTargetsRiscV64Registration`

`EzTargets` holds the concrete CPU architecture backends. Right now EzPacker ships with **`X86_64`** (Win64 & SysV) and **`RiscV64`** (RV64GCV / LP64D), both structured identically so adding a third architecture (`ARM32` / `AArch64`) is completely mechanical.

---

## The Approach

Every target is split into two halves:
1. **Declarative DSL (`targets/<arch>/`):** `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf` compiled by `EzDslCli` into constexpr C++ tables + auto-wired `IMirTargetTransformInfo`.
2. **Thin C++ target hooks:** Only the stuff that can't be expressed as a flat table — flag-based comparisons, weird fixed-reg instructions, frame prologues/epilogues, binary encoding quirks, branch relaxation, and relocation mapping.

```mermaid
flowchart LR
    DSL["targets/<arch>/*.tdf,.rdf,.tidf,.edf,.isdf,.lad,.ccdf"] --> Cli["EzDslCli"]
    Cli --> Gen["build/EzTargets/<Arch>/generated/"]
    Gen --> Hooks["Thin C++ Hooks (ISel, RA, Frame, Encoder, Relaxer, Reloc)"]
    Hooks --> Reg["*Registration (self-registers into TargetResolver)"]
```

---

## Supported Architectures & Hard-Won Invariants

### `X86_64/` (`x86_64`)
- **ABIs & Formats:** System V AMD64 (`X86_64ElfBinaryDesc`, ELF64) and Microsoft x64 / Win64 (`X86_64CoffBinaryDesc`, PE/COFF).
- **Sub-components:** `X86_64Lowering`, `X86_64TargetInstructionSelector`, `X86AddressingModeMatcher` (folds `[base + idx*scale + disp]` SIB addressing), `X86_64RegisterAllocator`, `X86_64FrameLowerer`, `X86_64InstructionEncoder` (REX/VEX/ModRM/SIB/disp/imm), `X86_64CodeEmitter`, `BranchRelaxer` (`rel8` -> `rel32` widening), `X86_64RelocationResolver`.
- **Key Invariants:**
  - **Win64 vs SysV stack:** Win64 reserves a 32-byte home/shadow space before every `CALL` and emits `.pdata`/`.xdata` SEH unwind tables; SysV uses 16-byte stack alignment + `.eh_frame` CFI.
  - **ELF PC-relative addend (`-4`):** On `EM_X86_64`, RIP-relative relocations (`R_X86_64_PC32` / `PLT32`) use `addend = -4` because the CPU computes `RIP` from the *next* instruction. `EmissionEngine` scopes this `-4` strictly to `EM_X86_64` so it never corrupts RISC-V relocations.
  - **x87-free FP/SIMD:** All scalar floats and 128/256-bit vectors run on SSE/SSE2/AVX registers.

### `RiscV64/` (`riscv64`)
- **ABI & Format:** LP64D (`RiscV64ElfBinaryDesc`, Linux ELF64). Verified live under `qemu-riscv64` on Linux CI!
- **Sub-components:** `RiscV64Lowering`, `RiscV64TargetInstructionSelector`, `RiscV64RegisterAllocator`, `RiscV64FrameLowerer`, `RiscV64InstructionEncoder` (32-bit R/I/S/B/U/J + 16-bit C compressed), `RiscV64CodeEmitter`, `RiscV64BranchRelaxer` (inverts out-of-range conditional branches over a `JAL` trampoline), `RiscV64RelocationResolver`.
- **Key Invariants (learned the hard way — don't break these!):**
  1. **ELF `e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`):** `Elf64Writer` sets `0x0004` for `EM_RISCV` so `riscv64-linux-gnu-gcc` / `ld` accepts the object as LP64D instead of rejecting it as soft-float.
  2. **Reserved `x1` (`ra`):** `RiscV64RegisterAllocator::collectTargetReservedRegs` reserves `x0`, `x1` (`ra`), `x3` (`gp`), and `x4` (`tp`). If `ra` isn't reserved, the allocator assigns a temp variable to `x1` and `RET` jumps to garbage.
  3. **Non-leaf `s0` + `ra` save/restore:** `RiscV64FrameLowerer` scans for any `CALL`/`JAL`/`JALR` and forces `s0` + `ra` prologue save and epilogue restore even if the function has no stack locals, because `JAL` clobbers `ra`.
  4. **4-byte `JAL` relocation (`R_RISCV_JAL = 17`, `addend = 0`):** Direct 4-byte `JAL` calls map `BranchRel32` to `R_RISCV_JAL` (17), *not* 8-byte `R_RISCV_CALL_PLT` (which expects an `AUIPC`+`JALR` pair).
  5. **Global/function address materialization (`LUI` + `ADDI`):** `RiscV64TargetInstructionSelector::selectMOV` lowers symbolic global addresses into a 2-instruction `LUI` (`AbsHi20` -> `R_RISCV_HI20 = 26`) + `ADDI64ri` (`AbsLo12` -> `R_RISCV_LO12_I = 27`) sequence instead of a single 12-bit `ADDI`.

```text
// Example: Materializing a global array address on RiscV64
// MIR:    %ptr = MOV @g_table
// Lowered:
  LUI    x10, %hi(g_table)      ; R_RISCV_HI20   (type 26, addend 0)
  ADDI   x10, x10, %lo(g_table) ; R_RISCV_LO12_I (type 27, addend 0)
```

---

## Adding a New Target (e.g., `ARM32` / `AArch64`)
1. Create `EzTargets/<Arch>/` with its `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf` specs.
2. Wire `EzDslCli` in `EzTargets/<Arch>/CMakeLists.txt` — `TargetDesc` and `IMirTargetTransformInfo` come out automatically.
3. Implement the thin C++ hooks (`Lowering`, `TargetInstructionSelector`, `RegisterAllocator`, `FrameLowerer`, `InstructionEncoder`, `BranchRelaxer`, `CodeEmitter`, `RelocationResolver`, `*BinaryDesc`, `Registration`).
4. Register the target in `EzTargets/CMakeLists.txt` and `EzCompiler`.
5. Run `cmake -P CMake/CheckTargetAbstractionLint.cmake` to confirm 0 target leaks into `EzMir`.

---

## Tests
- `EzTripleTestSuite`: `T_X86_64TargetDesc`, `T_X86_64RelocationResolver`, `T_RiscV64TargetDesc`, `T_RiscV64RelocationResolver`, `T_TargetExtensionSet`.
- `EzCodeEmitterTestSuite`: `T_X86_64Encoding`, `T_X86_64CodeEmitter`, `T_RiscV64Encoding`, `T_RiscV64CodeEmitter`.
- `EzCompilerEndToEndTests`: Win64 + SysV runtime tests, x86_64 & RISC-V 64 ELF validators + 6 live `qemu-riscv64` execution tests on Linux CI, `DebugSmoke_Dwarf5_RiscV64`, `T_DebugInfoEmission`.

```bash
ctest --test-dir build -R "X86_64|RiscV64" --output-on-failure
```
