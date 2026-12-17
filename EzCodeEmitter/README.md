# EzCodeEmitter

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCodeEmitter` (shared library) | **Dependencies:** `EzMir`, `EzCore`

`EzCodeEmitter` serializes lowered machine MIR directly into relocatable **ELF64 (`.o`)** and **PE/COFF (`.obj`)** object files along with **DWARF v5** and **Microsoft CodeView CV8** debug sections — completely eliminating external assemblers (`as`, `ml64`, `llvm-mc`).

---

## Emission & Section Finalization Flow

```mermaid
flowchart TD
    In["Lowered Machine MIR + MirDebugMetadata"] --> TargetEmit["Target CodeEmitter (X86_64CodeEmitter / RiscV64CodeEmitter)"]
    TargetEmit --> Relax["Target BranchRelaxer (X86 rel8->rel32 / RV64 branch invert+JAL)"]
    Relax --> Nodes["CodeSection PMR Node Stream (Data · Label · Align) -> finalize()"]
    Nodes --> Patch["TargetRelocationResolver::patch() (intra-section PC/branch displacements)"]
    Patch --> Ctx["CodeEmitterContext (Sections, Symbols, External CodeRelocations, Unwind)"]
    Ctx --> Dbg{"Debug Info (-g)?"}
    Dbg -->|"ELF / dwarf5"| D5["Dwarf5Emitter (.debug_str, .debug_line_str, .debug_abbrev, .debug_info, .debug_line, .debug_frame)"]
    Dbg -->|"COFF / codeview"| CV["CodeViewEmitter (CV8 C13 .debug$T, .debug$S)"]
    D5 --> ELF["Elf64Writer -> output.o"]
    CV --> COFF["CoffWriter -> output.obj"]
    Dbg -->|"Disabled"| Writers["Elf64Writer / CoffWriter"]
```

> **Note on `BranchRelaxer` placement:** `GenericCodeEmitter` (`include/GenericCodeEmitter.h`) is a pure abstract interface defining section emission and `getEmitMarker()` / `resolveEmitMarker()` hooks. Concrete instruction encoders and branch relaxers (`EzTargets::X86_64::BranchRelaxer` and `EzTargets::RiscV64::RiscV64BranchRelaxer`) live inside `EzTargets/` where ISA encoding widths are known.

---

## Exact `TargetCodeRelocationType` Mapping

`CodeEmitterContext` records target-neutral relocation kinds (`enum class TargetCodeRelocationType`), which `Elf64Writer` (`EM_X86_64 = 62`, `EM_RISCV = 243`) and `CoffWriter` (`IMAGE_FILE_MACHINE_AMD64 = 0x8664`) translate into native binary relocation entries:

| `TargetCodeRelocationType` | ELF64 `x86_64` | ELF64 `riscv64` | PE/COFF `x86_64` | Purpose |
| :--- | :--- | :--- | :--- | :--- |
| `Absolute64` | `R_X86_64_64` (`1`) | `R_RISCV_64` (`2`) | `IMAGE_REL_AMD64_ADDR64` (`1`) | 64-bit pointer initializers & jump tables |
| `Absolute32` | `R_X86_64_32` (`10`) | `R_RISCV_32` (`1`) | `IMAGE_REL_AMD64_ADDR32` (`2`) | 32-bit absolute symbol references |
| `PCRel32` | `R_X86_64_PC32` (`2`, addend `-4`) | `R_RISCV_PCREL_HI20` / PC disp | `IMAGE_REL_AMD64_REL32` (`4`) | RIP/PC-relative data access |
| `BranchRel32` | `R_X86_64_PLT32` (`4`, addend `-4`) | `R_RISCV_JAL` (`17`, addend `0`) | `IMAGE_REL_AMD64_REL32` (`4`) | Direct near `CALL` / `JMP` / 4-byte `JAL` |
| `PLTRel32` | `R_X86_64_PLT32` (`4`, addend `-4`) | `R_RISCV_CALL_PLT` (`19`) | `IMAGE_REL_AMD64_REL32` (`4`) | Explicit PLT procedure calls |
| `GOTPCREL` | `R_X86_64_GOTPCREL` (`9`, addend `-4`) | `R_RISCV_GOT_HI20` (`20`) | `IMAGE_REL_AMD64_REL32` (`4`) | `-fPIC` GOT-indirect global access |
| `AbsHi20` | — | `R_RISCV_HI20` (`26`, addend `0`) | — | RISC-V `LUI` upper 20-bit address |
| `AbsLo12` | — | `R_RISCV_LO12_I` (`27`, addend `0`) | — | RISC-V `ADDI` lower 12-bit address |
| `SecRel32` / `SectionIdx16` | — | — | `SECREL` (`11`) / `SECTION` (`10`) | CodeView CV8 debug symbol locations |

---

## Sub-Components

1. **`CodeSection` & `CodeEmitterContext` (`include/CodeSection.h`, `include/CodeEmitterContext.h`):**
   - `CodeSection` records an intrusive PMR doubly-linked stream of `SectionNode` items (`Data`, `Label`, `Align`). Calling `finalize()` resolves padding, binds `CodeLabel` byte offsets, and flattens `m_buffer` for O(1) `patch32`/`patch64` displacement fixups.
2. **Object Format Writers (`include/ObjectFormat/`, `src/ObjectFormat/`):**
   - **`Elf64Writer`:** Emits ELF64 headers, section headers, `.symtab` (strictly ordering `STB_LOCAL` before `STB_GLOBAL` symbols), `.strtab`, `.shstrtab`, `.rela.*` explicit-addend relocations, and `.eh_frame`. Automatically sets `e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`) when `e_machine == EM_RISCV`.
   - **`CoffWriter`:** Emits PE/COFF `.obj` headers, `>8`-char string-table section/symbol names, extended relocation overflow (`IMAGE_SCN_LNK_NRELOC_OVFL` when a section exceeds 65,535 relocations, needed for `sqlite3.c`), and Win64 SEH `.pdata`/`.xdata`.
3. **Debug Info Emitters (`include/Debug/`, `src/Debug/`):**
   - **`Dwarf5Emitter`:** Emits DWARF v5 `.debug_str`, `.debug_line_str`, `.debug_abbrev`, `.debug_info`, `.debug_line`, and `.debug_frame`, encoding local stack variables via `DW_OP_fbreg` for `gdb` / `lldb`.
   - **`CodeViewEmitter`:** Emits Microsoft CodeView CV8 C13 `.debug$T` (types) and `.debug$S` (symbols, line tables, file checksums) for `.pdb` generation via `lld-link` / `link.exe`.

---

## Tests (`tests/EzCodeEmitterTestSuite/`)

8 GoogleTest binaries (`T_BranchRelaxation`, `T_DebugInfoEmitters`, `T_ObjectFormatWriters`, `T_RiscV64CodeEmitter`, `T_RiscV64Encoding`, `T_StressAndSanitizers`, `T_X86_64CodeEmitter`, `T_X86_64Encoding`):

```bash
ctest --test-dir build -R "^T_(BranchRelaxation|DebugInfoEmitters|ObjectFormatWriters|RiscV64CodeEmitter|RiscV64Encoding|StressAndSanitizers|X86_64CodeEmitter|X86_64Encoding)$" --output-on-failure
```
