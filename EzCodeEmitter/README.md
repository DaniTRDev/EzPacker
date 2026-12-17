# EzCodeEmitter

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCodeEmitter` (shared library)

`EzCodeEmitter` turns lowered target MIR directly into machine-code bytes, relocatable object files (ELF64 `.o` and PE/COFF `.obj`), and binary debug sections (DWARF v5 and CodeView CV8) — with zero external assembler (`as` / `ml64`) involved.

---

## The Approach

Generating text assembly and spawning `as` wastes a ton of compile time on string formatting, disk I/O, and process startup, plus it forces you to install target assemblers for cross-compilation. Instead, `EzCodeEmitter` encodes instructions straight into in-memory `CodeSection` byte buffers, relaxes out-of-range short branches in a fast fixed-point loop, and writes standard `.o`/`.obj` containers directly to disk.

```mermaid
flowchart TD
    MIR["Lowered Target MIR + MirDebugMetadata"] --> Enc["GenericCodeEmitter + Target Encoder (.edf tables)"]
    Enc --> Relax{"Any branch out of range?"}
    Relax -->|yes: widen rel8->rel32 or invert+JAL| Enc
    Relax -->|converged| Ctx["CodeEmitterContext (Sections, Symbols, Relocations, Line Offsets)"]
    Ctx --> Dbg{"-g enabled?"}
    Dbg -->|ELF| D5["Dwarf5Emitter (.debug_info, .debug_abbrev, .debug_line, .debug_str, .debug_frame)"]
    Dbg -->|COFF| CV["CodeViewEmitter (.debug$S, .debug$T)"]
    D5 --> ELF["Elf64Writer -> output.o"]
    CV --> COFF["CoffWriter -> output.obj"]
    Dbg -->|no| Obj["Elf64Writer / CoffWriter"]
```

---

## Relocation Mapping Table (`TargetCodeRelocationType`)

`CodeEmitterContext` records target-neutral relocation kinds, which the object writers + target binary descriptors translate to native ELF64 or COFF relocation numbers:

| `TargetCodeRelocationType` | ELF64 `x86_64` | ELF64 `riscv64` | PE/COFF `x86_64` | Typical Use |
| :--- | :--- | :--- | :--- | :--- |
| `Rel32` / `PcRel32` | `R_X86_64_PC32` (2, addend `-4`) | `R_RISCV_PCREL_*` | `IMAGE_REL_AMD64_REL32` (4) | RIP-relative global access |
| `CallRel32` / `BranchRel32` | `R_X86_64_PLT32` (4, addend `-4`) | `R_RISCV_JAL` (17, addend `0`) | `IMAGE_REL_AMD64_REL32` (4) | Direct `CALL` / `JAL` targets |
| `AbsHi20` | — | `R_RISCV_HI20` (26, addend `0`) | — | RISC-V `LUI` upper 20-bit sym addr |
| `AbsLo12` | — | `R_RISCV_LO12_I` (27, addend `0`) | — | RISC-V `ADDI` lower 12-bit sym addr |
| `Abs64` | `R_X86_64_64` (1) | `R_RISCV_64` (2) | `IMAGE_REL_AMD64_ADDR64` (1) | Pointer tables / global initializers |

---

## Sub-Components & Invariants

### 1. Section Buffers & Branch Relaxation (`CodeSection.h`, `CodeEmitterContext.h`, `GenericCodeEmitter.h`)
- `CodeSection`: Growable byte buffer with alignment padding, local/global symbol offsets, and relocation lists.
- `GenericCodeEmitter`: Encodes instructions, binds basic-block labels, and loops until the target's `BranchRelaxer` stops widening jumps (x86 `rel8` -> `rel32`; RISC-V conditional branch inversion over a `JAL` trampoline).

### 2. Object Writers (`ObjectFormat/Elf64Writer.cpp`, `CoffWriter.cpp`)
- **`Elf64Writer`:** Emits ELF64 headers, `.symtab` (strictly local symbols before global symbols per ELF spec), `.strtab`, `.shstrtab`, `.rela.*` explicit-addend relocations, `.eh_frame`, and `.debug_*`. **RISC-V invariant:** sets `ehdr.e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`) whenever `e_machine == EM_RISCV`.
- **`CoffWriter`:** Emits PE/COFF `.obj` files, long-name string table entries, Win64 SEH `.pdata`/`.xdata`, deterministic `.str.` symbol naming across `-j1`/`-jN`, and `.debug$S`/`.debug$T`.

### 3. Debug Info Emitters (`Debug/Dwarf5Emitter.cpp`, `CodeViewEmitter.cpp`)
- **`Dwarf5Emitter`:** Serializes DWARF v5 `.debug_info`, `.debug_abbrev`, `.debug_line` (line-number state machine mapping `.text` PCs to source lines), `.debug_str`, and `.debug_frame` using ULEB128/SLEB128. Local stack variables use `DW_OP_fbreg` relative to the frame base so `gdb` can `info locals` and `print x` at breakpoints.
- **`CodeViewEmitter`:** Serializes Microsoft CodeView CV8 C13 `.debug$S` (symbols, line subsections, file checksums) and `.debug$T` (type records) so `lld-link` / `link.exe` can generate real `.pdb` files.

---

## Tests (`tests/EzCodeEmitterTestSuite`)
8 GoogleTest binaries:
`T_BranchRelaxation`, `T_DebugInfoEmitters`, `T_ObjectFormatWriters` (includes `TestElf64RiscV64SetsLp64dFloatAbiFlag`), `T_RiscV64CodeEmitter`, `T_RiscV64Encoding`, `T_StressAndSanitizers`, `T_X86_64CodeEmitter`, `T_X86_64Encoding`.

```bash
ctest --test-dir build -R "^T_(BranchRelaxation|DebugInfoEmitters|ObjectFormatWriters|RiscV64CodeEmitter|RiscV64Encoding|StressAndSanitizers|X86_64CodeEmitter|X86_64Encoding)$" --output-on-failure
```
