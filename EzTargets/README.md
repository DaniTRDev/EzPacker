# EzTargets

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzTargetsX86_64`, `EzTargetsX86_64Dsl`, `EzTargetsX86_64Registration`, `EzTargetsRiscV64`, `EzTargetsRiscV64Dsl`, `EzTargetsRiscV64Registration`

`EzTargets` implements EzPacker's concrete CPU architecture backends: **`X86_64`** (System V AMD64 & Microsoft Win64) and **`RiscV64`** (RV64GCV + Bitmanip, LP64D).

---

## Target Structure: 6 Declarative DSL Specs + Thin C++ Hooks

Every architecture directory (`EzTargets/<Arch>/`) follows an identical split:

```mermaid
flowchart LR
    subgraph DSL["EzTargets/<Arch>/targets/<arch>/ (6 Files)"]
        F1["<arch>.tdesc (Target + Regs)"]
        F2["<arch>_calling_conv.ezcc"]
        F3["<arch>_instructions.idf (+ ENCODING)"]
        F4["<arch>_legalize.lad"]
        F5["<arch>_rules.lrd"]
        F6["<arch>_patterns.isf"]
    end
    Plugin["<Arch>/Dsl/ (EncodingDialect plugin)"] --> Cli["EzDslCli (Build Time)"]
    DSL --> Cli
    Cli --> Gen["build/EzTargets/<Arch>/generated/<arch>/"]
    Gen --> Hooks["<Arch>/src/ (ISel, RA, Frame, Encoder, BranchRelaxer, Reloc, CodeEmitter)"]
    Hooks --> Reg["<Arch>/Registration/ -> TargetResolver"]
```

---

## Shipped Architectures & Critical Invariants

### 1. `X86_64/` (`"x86_64"`)
- **DSL Inputs (`EzTargets/X86_64/targets/x86_64/`):** `x86_64.tdesc`, `x86_64_calling_conv.ezcc`, `x86_64_instructions.idf`, `x86_64_legalize.lad`, `x86_64_rules.lrd`, `x86_64_patterns.isf`.
- **ABIs & Binary Descriptors:**
  - `SysV_AMD64` (`X86_64ElfBinaryDesc`, ELF64, default on Linux, 128-byte red-zone, `.eh_frame` CFI).
  - `Win64` (`X86_64CoffBinaryDesc`, PE/COFF, default on Windows, 32-byte home/shadow space, `.pdata`/`.xdata` SEH unwind).
- **ISA Extensions:** `sse`, `sse2` (enabled by default); optional `sse3`, `ssse3`, `sse4a`, `sse4_1`, `sse4_2`, `avx`, `avx2` (toggled via `-mattr` / `-mavx2`). Scalar floats and 128/256-bit SIMD run purely on XMM/YMM (zero legacy x87 stack usage).
- **Key C++ Components & Invariants:**
  - **`X86AddressingModeMatcher`:** Folds `ADD`/`SHL`/constant displacements into a single x86 SIB `[base + index*scale + disp32]` memory operand during ISel.
  - **`X86_64RegisterAllocator`:** Uses `r11` as dedicated `DALLOC` stack-probe/adjustment scratch and rematerializes integer/float immediate moves instead of spilling.
  - **`X86_64InstructionEncoder` & `BranchRelaxer`:** Encodes REX/VEX/ModRM/SIB/disp/imm bytes and iteratively widens out-of-range short `rel8` jumps into `rel32` near jumps.
  - **ELF RIP-Relative `-4` Addend Scope:** x86-64 RIP-relative fields measure displacement from the *end* of the instruction/field (`R_X86_64_PC32` / `R_X86_64_PLT32` use `addend = -4`). `EmissionEngine` scopes this `-4` strictly to `EM_X86_64` so it never leaks into `EM_RISCV`.

### 2. `RiscV64/` (`"riscv64"`, `"riscv"`, `"risc-v"`)
- **DSL Inputs (`EzTargets/RiscV64/targets/riscv64/`):** `riscv64.tdesc`, `riscv64_calling_conv.ezcc`, `riscv64_instructions.idf`, `riscv64_legalize.lad`, `riscv64_rules.lrd`, `riscv64_patterns.isf`.
- **ABI & Format:** `LP64D` (`RiscV64ElfBinaryDesc`, ELF64, `GPR`, `FPR`, and 128/256-bit `VR` register banks). Executed live under `qemu-riscv64` in Linux CI.
- **ISA Extensions:** `rv64m`, `rv64a`, `rv64f`, `rv64d`, `rv64v` (enabled by default); optional `rv64c` (16-bit compressed), `zba`, `zbb`, `zbc`, `zbs`.
- **Hard-Won RISC-V Invariants (Do Not Regress):**
  1. **ELF Header `e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`):** Set by `Elf64Writer` whenever `e_machine == EM_RISCV` so GNU/LLVM `riscv64` linkers accept LP64D objects instead of rejecting them as soft-float.
  2. **Permanently Reserved GPRs (`x0`, `x1`/`ra`, `x3`/`gp`, `x4`/`tp`):** `RiscV64RegisterAllocator::collectTargetReservedRegs` reserves `x1` (`ra`) alongside `zero`/`gp`/`tp` so leaf functions never allocate a temporary into `x1` and clobber the return address before `jalr x0, x1, 0` (`ret`).
  3. **Non-Leaf `s0` + `ra` Frame Save/Restore:** `RiscV64FrameLowerer` scans for any `CALL`/`JAL`/`JALR` and forces `s0` + `ra` prologue save and epilogue restore even when the function has zero local stack variables.
  4. **Direct `JAL` Relocation (`R_RISCV_JAL = 17`, `addend = 0`):** Single 4-byte `JAL` calls map `BranchRel32` to `R_RISCV_JAL` (`17`), never 8-byte `R_RISCV_CALL_PLT` (which requires an `AUIPC`+`JALR` pair).
  5. **Global/Function Symbol Materialization (`LUI` + `ADDI`):** `RiscV64TargetInstructionSelector` materializes symbolic addresses via `LUI` (`AbsHi20` -> `R_RISCV_HI20 = 26`) + `ADDI64ri` (`AbsLo12` -> `R_RISCV_LO12_I = 27`), with `RiscV64BranchRelaxer` inverting out-of-range conditional branches over a `JAL` trampoline and RVV vector lowering caching `(vl, vtypei)` per basic block to elide redundant `vsetivli`/`vsetvli` instructions.

---

## Adding a New CPU Target (e.g., `AArch64`)

1. Add `EzTargets/<Arch>/Dsl/` (encoding dialect plugin for `EzDslCli`) and `EzTargets/<Arch>/targets/<arch>/` with the 6 DSL files (`.tdesc`, `.ezcc`, `.idf`, `.lad`, `.lrd`, `.isf`).
2. Wire the 6 `EzDslGen*` CMake helpers in `EzTargets/<Arch>/CMakeLists.txt` — `TargetDesc` and `IMirTargetTransformInfo` (`TargetTransformInfoAdapter`) are generated automatically.
3. Implement the C++ hooks (`TargetInstructionSelector`, `RegisterAllocator`, `FrameLowerer`, `InstructionEncoder`, `BranchRelaxer`, `CodeEmitter`, `RelocationResolver`, `*BinaryDesc`, and `Registration`).
4. Register the target in `EzTargets/CMakeLists.txt`, `EzDsl/Cli/src/Main.cpp`, and `EzCompiler/src/Main.cpp`.
5. Verify `cmake -P CMake/CheckTargetAbstractionLint.cmake` reports **0 violations**.

---

## Tests

```bash
ctest --test-dir build -R "X86_64|RiscV64" --output-on-failure
```
